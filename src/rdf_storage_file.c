/* -*- Mode: c; c-basic-offset: 2 -*-
 *
 * rdf_storage_file.c - RDF Storage in a file, using an in-memory store
 *
 * Copyright (C) 2004-2008, David Beckett http://www.dajobe.org/
 * Copyright (C) 2004-2004, University of Bristol, UK http://www.bristol.ac.uk/
 * 
 * This package is Free Software and part of Redland http://librdf.org/
 * 
 * It is licensed under the following three licenses as alternatives:
 *   1. GNU Lesser General Public License (LGPL) V2.1 or any newer version
 *   2. GNU General Public License (GPL) V2 or any newer version
 *   3. Apache License, V2.0 or any newer version
 * 
 * You may not use this file except in compliance with at least one of
 * the above three licenses.
 * 
 * See LICENSE.html or LICENSE.txt at the top of this package for the
 * complete terms and further detail along with the license texts for
 * the licenses in COPYING.LIB, COPYING and LICENSE-2.0.txt respectively.
 * 
 * 
 */


#ifdef HAVE_CONFIG_H
#include <rdf_config.h>
#endif

#ifdef WIN32
#include <win32_rdf_config.h>
#endif

#include <stdio.h>
#include <string.h>
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#ifdef HAVE_ERRNO_H
#include <errno.h>
#endif
#include <sys/types.h>

#include <redland.h>


typedef struct
{
  librdf_model* model;
  librdf_storage* storage;
  int changed;

  /* 'uri' factory only */
  librdf_uri* uri;
  /* 'file' factory only */
  size_t name_len;  
  char *name;
  /* open a file that cannot be fully read ('file' factory only) */
  int recover;
  /* set if the graph has only part of the file, so must not replace it */
  int incomplete;

  /* serializing format ('file' factory only) */
  char *format_name;
} librdf_storage_file_instance;


/* prototypes for local functions */
static int librdf_storage_file_init(librdf_storage* storage, const char *name, librdf_hash* options);
static int librdf_storage_file_open(librdf_storage* storage, librdf_model* model);
static int librdf_storage_file_close(librdf_storage* storage);
static int librdf_storage_file_size(librdf_storage* storage);
static int librdf_storage_file_add_statement(librdf_storage* storage, librdf_statement* statement);
static int librdf_storage_file_add_statements(librdf_storage* storage, librdf_stream* statement_stream);
static int librdf_storage_file_remove_statement(librdf_storage* storage, librdf_statement* statement);
static int librdf_storage_file_contains_statement(librdf_storage* storage, librdf_statement* statement);
static librdf_stream* librdf_storage_file_serialise(librdf_storage* storage);
static librdf_stream* librdf_storage_file_find_statements(librdf_storage* storage, librdf_statement* statement);

static int librdf_storage_file_sync(librdf_storage *storage);

static void librdf_storage_file_register_factory(librdf_storage_factory *factory);


/*
 * librdf_storage_file_parse:
 * @storage: the storage
 * @fh: file handle to read from
 * @format_name: name of parser to use
 * @model: model to add the triples to
 *
 * Parse the content of a file, failing if there is any error in it.
 *
 * Return value: non-0 on failure
 */
static int
librdf_storage_file_parse(librdf_storage* storage, FILE* fh,
                          const char *format_name, librdf_model* model)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  librdf_parser *parser;
  librdf_hash* bnode_hash;
  unsigned long errors_count;
  int c;
  int rc = 1;

  c = getc(fh);
  if(c == EOF)
    /* An empty file is an empty graph in any format */
    return ferror(fh);
  ungetc(c, fh);

  /* Parsing forgets the blank nodes seen so far, but the caller may be in
   * the middle of parsing something else, so keep them
   */
  bnode_hash = storage->world->bnode_hash;
  storage->world->bnode_hash = NULL;

  parser = librdf_new_parser(storage->world, format_name, NULL, NULL);
  if(!parser)
    goto tidy;

  /* Some parsers skip over errors and return success, so count them */
  errors_count = storage->world->errors_count;
  rc = librdf_parser_parse_file_handle_into_model(parser, fh, 0, context->uri,
                                                  model);
  if(ferror(fh) || errors_count != storage->world->errors_count)
    rc = 1;

  librdf_free_parser(parser);

  tidy:
  if(storage->world->bnode_hash)
    librdf_free_hash(storage->world->bnode_hash);
  storage->world->bnode_hash = bnode_hash;

  return rc;
}


/*
 * librdf_storage_file_read:
 * @storage: the storage
 * @format_name: name of parser to use
 *
 * Read the content of the file, if there is one, into the graph.
 *
 * The file has to be read without any error. Saving the graph replaces the
 * file, so anything that was not read would be lost. With the recover option,
 * a file with errors gives a graph of what was read that cannot be changed.
 *
 * Return value: non-0 on failure
 */
static int
librdf_storage_file_read(librdf_storage* storage, const char *format_name)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  FILE *fh;
  int rc;

  /* Open it by name since not every name survives being turned into a URI */
  fh = fopen(context->name, "rb");
  if(!fh) {
    if(errno == ENOENT)
      return 0;

    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "failed to open file '%s' - %s", context->name,
               strerror(errno));
    return 1;
  }

  rc = librdf_storage_file_parse(storage, fh, format_name, context->model);
  fclose(fh);

  if(rc && context->recover) {
    context->incomplete = 1;
    librdf_log(storage->world, 0, LIBRDF_LOG_WARN, LIBRDF_FROM_STORAGE, NULL,
               "File '%s' was not fully read as %s - opened read-only with the %d triples found",
               context->name, format_name, librdf_model_size(context->model));
    return 0;
  }

  if(rc)
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Cannot open file '%s' as a store since it was not fully read as %s and saving would lose the rest",
               context->name, format_name);

  return rc;
}


/*
 * librdf_storage_file_check:
 * @storage: the storage
 * @name: name of the file that the graph was written to
 *
 * Check that a newly written file has all of the graph and can be opened.
 *
 * Not every graph can be written in every format, and the serializers do
 * not always notice. Triples are counted rather than compared, since some
 * formats change blank node names or the case of a language.
 *
 * Return value: non-0 on failure
 */
static int
librdf_storage_file_check(librdf_storage* storage, const char *name)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  /* Different triples may become the same one when written, so read them into
   * a store that removes duplicates. The hashes store is much faster at that
   * but cannot hold a URI over 64K, so try the memory store before failing.
   */
  static const char* const store_names[2] = { "hashes", "memory" };
  const char *format_name;
  FILE *fh;
  int size;
  int new_size = 0;
  int i;
  int rc = 0;

  format_name = context->format_name ? context->format_name : "rdfxml";
  size = librdf_model_size(context->model);

  fh = fopen(name, "rb");
  if(!fh) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "failed to open file '%s' - %s", name, strerror(errno));
    return 1;
  }

  for(i = 0; i < 2 && !rc; i++) {
    librdf_storage* new_storage;
    librdf_model* new_model = NULL;

    rewind(fh);
    rc = 1;
    new_storage = librdf_new_storage(storage->world, store_names[i], NULL,
                                     i ? NULL : "hash-type='memory'");
    if(new_storage)
      new_model = librdf_new_model(storage->world, new_storage, NULL);
    if(new_model) {
      rc = librdf_storage_file_parse(storage, fh, format_name, new_model);
      new_size = librdf_model_size(new_model);
      librdf_free_model(new_model);
    }
    if(new_storage)
      librdf_free_storage(new_storage);

    if(new_size >= size)
      break;
  }
  fclose(fh);

  if(rc)
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Cannot save to file '%s' since the graph cannot be read back after writing it as %s",
               context->name, format_name);
  else if(new_size < size) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Cannot save to file '%s' since only %d of %d triples can be written as %s",
               context->name, new_size, size, format_name);
    rc = 1;
  }

  return rc;
}


/* functions implementing storage api */
static int
librdf_storage_file_init(librdf_storage* storage, const char *name,
                         librdf_hash* options)
{
  char *name_copy;
  char *contexts;
  int rc = 1;
  int is_uri = !strcmp(storage->factory->name, "uri");
  const char *format_name = (is_uri ? "guess" : "rdfxml");
  librdf_storage_file_instance* context;

  context = LIBRDF_CALLOC(librdf_storage_file_instance*, 1, sizeof(*context));
  if(!context)
    goto done;

  librdf_storage_set_instance(storage, context);

  /* Cannot save contexts in a file; pass everything else on */
  contexts = librdf_hash_get_del(options, "contexts");
  if(contexts)
    LIBRDF_FREE(char*, contexts);

  context->format_name = librdf_hash_get_del(options, "format");
  if(context->format_name) {
    /* for 'file' and 'uri' storage, check this is a valid parser
     * for 'file' storage, also check this is a valid serializer 
     */
    if(!librdf_parser_check_name(storage->world, context->format_name) ||
       (!is_uri && !librdf_serializer_check_name(storage->world, context->format_name))) {
      librdf_log(storage->world, 0, LIBRDF_LOG_WARN, LIBRDF_FROM_STORAGE, NULL,
                 "Ignoring storage %s format option '%s' - using default format '%s'",
                 storage->factory->name, context->format_name, format_name);
      LIBRDF_FREE(char*, context->format_name);
      context->format_name = NULL;
    }

    if(context->format_name)
      format_name = context->format_name;
  }
  

  context->recover = (librdf_hash_get_as_boolean(options, "recover") > 0);

  if(is_uri)
    context->uri = librdf_new_uri(storage->world, (const unsigned char*)name);
  else {
    context->name_len = strlen(name);
    name_copy = LIBRDF_MALLOC(char*, context->name_len + 1);
    if(!name_copy)
      goto done;
    strcpy(name_copy,name);
    context->name = name_copy;
    context->uri = librdf_new_uri_from_filename(storage->world, context->name);
  }
  
  context->storage = librdf_new_storage_with_options(storage->world, 
                                                     NULL, NULL, 
                                                     options);
  if(!context->storage)
    goto done;
  
  context->model = librdf_new_model(storage->world, context->storage, NULL);
  if(!context->model)
    goto done;

  if(is_uri) {
    librdf_parser *parser;

    parser = librdf_new_parser(storage->world, format_name, NULL, NULL);
    if(!parser)
      goto done;
    librdf_parser_parse_into_model(parser, context->uri, NULL, context->model);
    librdf_free_parser(parser);
  } else {
    if(librdf_storage_file_read(storage, format_name))
      goto done;
  }

  context->changed = 0;

  rc = 0;

  done:

  /* no more options, might as well free them now */
  if(options)
    librdf_free_hash(options);

  return rc;
}


static void
librdf_storage_file_terminate(librdf_storage* storage)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  
  if (context == NULL)
    return;

  librdf_storage_file_sync(storage);

  if(context->format_name)
    LIBRDF_FREE(char*, context->format_name);

  if(context->name)
    LIBRDF_FREE(char*, context->name);

  if(context->uri)
    librdf_free_uri(context->uri);

  if(context->model)
     librdf_free_model(context->model);

  if(context->storage)
     librdf_free_storage(context->storage);

  LIBRDF_FREE(librdf_storage_file_instance, context);
}


static int
librdf_storage_file_open(librdf_storage* storage, librdf_model* model)
{
  return 0;
}


static int
librdf_storage_file_close(librdf_storage* storage)
{
  return librdf_storage_file_sync(storage);
}


static int
librdf_storage_file_size(librdf_storage* storage)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  return librdf_model_size(context->model);
}


/*
 * librdf_storage_file_start_change:
 * @storage: the storage
 *
 * Mark the graph as changed, if it can be.
 *
 * Return value: non-0 if the graph must not be changed
 */
static int
librdf_storage_file_start_change(librdf_storage* storage)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;

  if(context->incomplete) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Cannot change the graph of file '%s' since the file was not fully read",
               context->name);
    return 1;
  }

  context->changed = 1;
  return 0;
}


static int
librdf_storage_file_add_statement(librdf_storage* storage, librdf_statement* statement)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  if(librdf_storage_file_start_change(storage))
    return 1;
  return librdf_model_add_statement(context->model, statement);
}


static int
librdf_storage_file_add_statements(librdf_storage* storage,
                                   librdf_stream* statement_stream)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  if(librdf_storage_file_start_change(storage))
    return 1;
  return librdf_model_add_statements(context->model, statement_stream);
}


static int
librdf_storage_file_remove_statement(librdf_storage* storage, librdf_statement* statement)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  if(librdf_storage_file_start_change(storage))
    return 1;
  return librdf_model_remove_statement(context->model, statement);
}


static int
librdf_storage_file_contains_statement(librdf_storage* storage, librdf_statement* statement)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  return librdf_model_contains_statement(context->model, statement);
}


static librdf_stream*
librdf_storage_file_serialise(librdf_storage* storage)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  return librdf_model_as_stream(context->model);
}


static librdf_stream*
librdf_storage_file_find_statements(librdf_storage* storage, librdf_statement* statement)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  return librdf_model_find_statements(context->model, statement);
}


/*
 * librdf_storage_file_sync:
 * @storage: the storage
 *
 * Write the graph to the file, if it was changed.
 *
 * The graph is written to a new file that replaces the existing one only
 * once it is complete and has been read back without errors. The existing
 * file is kept as a backup. If anything fails the existing file is left in
 * place and the graph remains marked as changed, so that a later sync tries
 * again.
 *
 * Return value: non-0 on failure
 */
static int
librdf_storage_file_sync(librdf_storage *storage)
{
  librdf_storage_file_instance* context=(librdf_storage_file_instance*)storage->instance;
  char *backup_name = NULL;
  char *new_name = NULL;
  librdf_serializer* serializer;
  FILE *fh;
  unsigned long errors_count;
  int have_backup = 0;
  int write_errno = 0;
  int rc = 1;

  if(!context->changed)
    return 0;

  if(!context->name) {
    /* FIXME - URI cannot be written */
    context->changed=0;
    return 0;
  }

  /* name"~\0" */
  backup_name = LIBRDF_MALLOC(char*, context->name_len + 2);
  /* name".new\0" */
  new_name = LIBRDF_MALLOC(char*, context->name_len + 5);
  if(!backup_name || !new_name)
    goto tidy;

  strcpy(backup_name, (const char*)context->name);
  strcpy(backup_name + context->name_len, "~");
  strcpy(new_name, (const char*)context->name);
  strcpy(new_name + context->name_len, ".new");

  serializer = librdf_new_serializer(storage->world, context->format_name,
                                     NULL, NULL);
  if(!serializer)
    goto tidy;

  fh = fopen(new_name, "w+");
  if(!fh) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "failed to open file '%s' for writing - %s",
               new_name, strerror(errno));
    librdf_free_serializer(serializer);
    goto tidy;
  }

  /* Serializers skip triples they cannot write and return success */
  errors_count = storage->world->errors_count;
  rc = librdf_serializer_serialize_model_to_file_handle(serializer, fh,
                                                        context->uri,
                                                        context->model);
  if(errors_count != storage->world->errors_count)
    rc = 1;
  librdf_free_serializer(serializer);

  /* a full disk may only show up when the last of the output is written */
  if(fflush(fh)) {
    write_errno = errno;
    rc = 1;
  }
  if(ferror(fh))
    rc = 1;
  if(fclose(fh)) {
    if(!write_errno)
      write_errno = errno;
    rc = 1;
  }

  if(rc) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "failed to write file '%s'%s%s", new_name,
               write_errno ? " - " : "",
               write_errno ? strerror(write_errno) : "");
    remove(new_name);
    goto tidy;
  }

  rc = 1;
  if(librdf_storage_file_check(storage, new_name)) {
    remove(new_name);
    goto tidy;
  }

  if(!access((const char*)context->name, F_OK)) {
    if(rename(context->name, backup_name) < 0) {
      librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                 "rename of '%s' to '%s' failed - %s",
                 context->name, backup_name, strerror(errno));
      remove(new_name);
      goto tidy;
    }
    have_backup = 1;
  }

  if(rename(new_name, context->name) < 0) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "rename of '%s' to '%s' failed - %s",
               new_name, context->name, strerror(errno));

    /* restore the existing file */
    if(have_backup && rename(backup_name, context->name) < 0)
      librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                 "rename of '%s' to '%s' failed - %s",
                 backup_name, context->name, strerror(errno));
    remove(new_name);
    goto tidy;
  }

  context->changed = 0;
  rc = 0;

  tidy:
  if(new_name)
    LIBRDF_FREE(char*, new_name);
  if(backup_name)
    LIBRDF_FREE(char*, backup_name);

  return rc;
}


static librdf_node*
librdf_storage_file_get_feature(librdf_storage* storage, librdf_uri* feature)
{
  return NULL;
}


/** Local entry point for dynamically loaded storage module */
static void
librdf_storage_file_register_factory(librdf_storage_factory *factory) 
{
  factory->version            = LIBRDF_STORAGE_INTERFACE_VERSION;
  factory->init               = librdf_storage_file_init;
  factory->terminate          = librdf_storage_file_terminate;
  factory->open               = librdf_storage_file_open;
  factory->close              = librdf_storage_file_close;
  factory->size               = librdf_storage_file_size;
  factory->add_statement      = librdf_storage_file_add_statement;
  factory->add_statements     = librdf_storage_file_add_statements;
  factory->remove_statement   = librdf_storage_file_remove_statement;
  factory->contains_statement = librdf_storage_file_contains_statement;
  factory->serialise          = librdf_storage_file_serialise;
  factory->find_statements    = librdf_storage_file_find_statements;
  factory->sync               = librdf_storage_file_sync;
  factory->get_feature        = librdf_storage_file_get_feature;
}


/*
 * librdf_init_storage_file:
 * @world: world object
 *
 * INTERNAL - Initialise the built-in storage_file module.
 */
void
librdf_init_storage_file(librdf_world *world)
{
  librdf_storage_register_factory(world, "file", "Local file based store",
                                  &librdf_storage_file_register_factory);
  librdf_storage_register_factory(world, "uri",  "URI store (read-only)",
                                  &librdf_storage_file_register_factory);
}

