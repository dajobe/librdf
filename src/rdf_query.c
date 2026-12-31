/* -*- Mode: c; c-basic-offset: 2 -*-
 *
 * rdf_query.c - RDF Query Language/Syntax and Execution Interface
 *
 * Copyright (C) 2002-2008, David Beckett http://www.dajobe.org/
 * Copyright (C) 2002-2005, University of Bristol, UK http://www.bristol.ac.uk/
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
#include <ctype.h>
#include <sys/types.h>
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif

#include <redland.h>
#include <rdf_query.h>


/**
 * SECTION:query
 * @section_id: redland-query
 * @title: Querying
 * @short_description: RDF query languages and execution.
 *
 * Provides classes to create query objects and to execute them over
 * an RDF graph (#librdf_model) returning a #librdf_query_results
 * Query result limits and offsets can be set.
 */


#ifndef STANDALONE

/* prototypes for helper functions */
static void librdf_delete_query_factories(librdf_world *world);


/**
 * librdf_init_query:
 * @world: redland world object
 *
 * INTERNAL - Initialise the query module.
 * 
 * Initialises and registers all
 * compiled query modules.  Must be called before using any of the query
 * factory functions such as librdf_get_query_factory()
 **/
int
librdf_init_query(librdf_world *world) 
{
  int rc;
  
  /* Always have rasqal implementation available */
  rc = librdf_query_rasqal_constructor(world);
  if(rc)
    return rc;

#ifdef MODULAR_LIBRDF
#else
#ifdef STORAGE_VIRTUOSO
  librdf_init_query_virtuoso(world);
#endif
#endif

  return 0;
}


/**
 * librdf_finish_query:
 * @world: redland world object
 *
 * INTERNAL - Terminate the query module.
 *
 **/
void
librdf_finish_query(librdf_world *world) 
{
  librdf_query_rasqal_destructor(world);
  librdf_delete_query_factories(world);
}



/* helper functions */

/*
 * librdf_free_query_factory - delete a query factory
 */
static void
librdf_free_query_factory(librdf_query_factory *factory)
{
  if(factory) {
    if(factory->name)
      LIBRDF_FREE(librdf_query_factory, factory->name);
    if(factory->uri)
      librdf_free_uri(factory->uri);
    LIBRDF_FREE(librdf_query_factory, factory);
  }
}


/*
 * librdf_delete_query_factories - helper function to delete all the registered query factories
 */
static void
librdf_delete_query_factories(librdf_world *world)
{
  librdf_query_factory *factory, *next;
  
  for(factory=world->query_factories; factory; factory=next) {
    next=factory->next;
    librdf_free_query_factory(factory);
  }
  world->query_factories=NULL;
}


/* class methods */

/**
 * librdf_query_register_factory:
 * @world: redland world object
 * @name: the query language name
 * @uri_string: the query language URI string (or NULL if none)
 * @factory: pointer to function to call to register the factory
 *
 * Register a query factory.
 * 
 **/
REDLAND_EXTERN_C
void
librdf_query_register_factory(librdf_world *world, const char *name,
                              const unsigned char *uri_string,
                              void (*factory) (librdf_query_factory*)) 
{
  librdf_query_factory *query;

  librdf_world_open(world);

#if defined(LIBRDF_DEBUG) && LIBRDF_DEBUG > 1
  LIBRDF_DEBUG2("Received registration for query name %s\n", name);
#endif

  for(query = world->query_factories; query; query = query->next ) {
    if(!strcmp(query->name, name)) {
      librdf_log(world,
                 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_QUERY, NULL,
                 "query language %s already registered", query->name);
      return;
    }
  }

  query = LIBRDF_CALLOC(librdf_query_factory*, 1, sizeof(*query));
  if(!query)
    goto oom;

  query->name = LIBRDF_MALLOC(char*, strlen(name) + 1);
  if(!query->name)
    goto oom_tidy;
  strcpy(query->name, name);

  if(uri_string) {
    query->uri=librdf_new_uri(world, uri_string);
    if(!query->uri)
      goto oom_tidy;
  }

  query->next = world->query_factories;
  world->query_factories = query;

  /* Call the query registration function on the new object */
  (*factory)(query);

#if defined(LIBRDF_DEBUG) && LIBRDF_DEBUG > 1
  LIBRDF_DEBUG3("%s has context size %d\n", name, query->context_length);
#endif

  return;

  oom_tidy:
  librdf_free_query_factory(query);
  oom:
  LIBRDF_FATAL1(world, LIBRDF_FROM_QUERY, "Out of memory");
}


/**
 * librdf_get_query_factory:
 * @world: redland world object
 * @name: the factory name or NULL for the default factory
 * @uri: the factory URI or NULL for the default factory
 *
 * Get a query factory by name.
 * 
 * Return value: the factory object or NULL if there is no such factory
 **/
librdf_query_factory*
librdf_get_query_factory(librdf_world *world, 
                         const char *name, librdf_uri *uri) 
{
  librdf_query_factory *factory;

  librdf_world_open(world);

  /* return 1st query if no particular one wanted - why? */
  if(!name && !uri) {
    factory=world->query_factories;
    if(!factory) {
      LIBRDF_DEBUG1("No (default) query factories registered\n");
      return NULL;
    }
  } else {
    for(factory=world->query_factories; factory; factory=factory->next) {
      if(name && !strcmp(factory->name, name)) {
        break;
      }
      if(uri && factory->uri && librdf_uri_equals(factory->uri, uri)) {
        break;
      }
    }
    /* else FACTORY name not found */
    if(!factory) {
      LIBRDF_DEBUG3("No query language with name '%s' uri %s found\n", 
                    name, (uri ? (char*)librdf_uri_as_string(uri) : "NULL"));
      return NULL;
    }
  }
        
  return factory;
}

/**
 * librdf_query_languages_enumerate:
 * @world: #librdf_world
 * @counter: index into the list of query language syntaxes
 * @name: pointer to store the name of the query language syntax (or NULL)
 * @uri_string: pointer to store query language syntax URI string (or NULL)
 *
 * Get information on query language syntaxes.
 * 
 * All returned strings are shared and must be copied if needed to be
 * used dynamically.
 *
 * @deprecated: use librdf_query_language_get_description() to return
 * more information in a static structure.
 * 
 * Return value: non 0 on failure of if counter is out of range
 */
int
librdf_query_languages_enumerate(librdf_world* world,
                                 const unsigned int counter,
                                 const char **name,
                                 const unsigned char **uri_string)
{
  unsigned int i;
  librdf_query_factory *factory;

  LIBRDF_ASSERT_OBJECT_POINTER_RETURN_VALUE(world, librdf_world, 1);
  if(!name && !uri_string)
    return 1;

  librdf_world_open(world);
  
  factory = world->query_factories;
  if(!factory)
    return 1;

  for(i=0; factory && i<=counter ; i++, factory=factory->next) {
    if(i == counter) {
      if(name)
        *name=factory->name;
      if(uri_string) {
        if (factory->uri)
          *uri_string=librdf_uri_as_string(factory->uri);
        else
          *uri_string=NULL;
      }
      return 0;
    }
  }
        
  return 1;
}

/**
 * librdf_query_language_get_description:
 * @world: #librdf_world
 * @counter: index into the list of query language syntaxes
 *
 * Get a query language syntax description.
 *
 * Return value: description or NULL if counter is out of range
 */
const raptor_syntax_description*
librdf_query_language_get_description(librdf_world* world,
                                      unsigned int counter)
{
  librdf_world_open(world);

  return rasqal_world_get_query_language_description(world->rasqal_world_ptr,
                                                     counter);
}

/**
 * librdf_new_query:
 * @world: redland world object
 * @name: the name identifying the query language
 * @uri: the URI identifying the query language (or NULL)
 * @query_string: the query string
 * @base_uri: the base URI of the query string (or NULL)
 *
 * Constructor - create a new #librdf_query object.
 *
 * Return value: a new #librdf_query object or NULL on failure
 */
librdf_query*
librdf_new_query(librdf_world *world,
                 const char *name, librdf_uri *uri,
                 const unsigned char *query_string,
                 librdf_uri* base_uri)
{
  librdf_query_factory* factory;

  if(!world || !query_string)
    return NULL;

  librdf_world_open(world);

  factory=librdf_get_query_factory(world, name, uri);
  if(!factory)
    return NULL;

  return librdf_new_query_from_factory(world, factory, name, uri, 
                                       query_string, base_uri);
}


/**
 * librdf_new_query_from_query:
 * @old_query: the existing query #librdf_query to use
 *
 * Copy constructor - create a new librdf_query object from an existing one
 *
 * Should create a new query in the same context as the existing one
 * as appropriate.
 *
 * None of the query languages in Redland supports this at present, so it
 * logs an error and returns NULL.  Before Redland 1.0.18 it ended the
 * program instead.
 *
 * Return value: a new #librdf_query object or NULL on failure
 */
librdf_query*
librdf_new_query_from_query(librdf_query* old_query) 
{
  librdf_query* new_query;

  LIBRDF_ASSERT_OBJECT_POINTER_RETURN_VALUE(old_query, librdf_query, NULL);

  if(!old_query->factory->clone) {
    librdf_log(old_query->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_QUERY, NULL,
               "clone method not implemented for query factory %s",
               old_query->factory->name);
    return NULL;
  }

  new_query = LIBRDF_CALLOC(librdf_query*, 1, sizeof(*new_query));
  if(!new_query)
    return NULL;
  
  new_query->usage=1;

  new_query->context = LIBRDF_CALLOC(void*, 1,
                                     old_query->factory->context_length);
  if(!new_query->context) {
    librdf_free_query(new_query);
    return NULL;
  }

  new_query->world=old_query->world;

  /* do this now so librdf_free_query won't call new factory on
   * partially copied query
   */
  new_query->factory=old_query->factory;

  /* clone is assumed to do leave the new query in the same state
   * after an init() method on an existing query - i.e ready to use
   */
  if(old_query->factory->clone(new_query, old_query)) {
    librdf_free_query(new_query);
    return NULL;
  }

  return new_query;
}


/**
 * librdf_new_query_from_factory:
 * @world: redland world object
 * @factory: the factory to use to construct the query
 * @name: query language name
 * @uri: query language URI (or NULL)
 * @query_string: the query string
 * @base_uri: base URI of the query string (or NULL)
 *
 * Constructor - create a new #librdf_query object.
 *
 * Return value: a new #librdf_query object or NULL on failure
 */
librdf_query*
librdf_new_query_from_factory(librdf_world *world,
                              librdf_query_factory* factory,
                              const char *name, librdf_uri *uri,
                              const unsigned char *query_string,
                              librdf_uri *base_uri)
{
  librdf_query* query;

  if(!world || !query_string)
    return NULL;

  librdf_world_open(world);

  LIBRDF_ASSERT_OBJECT_POINTER_RETURN_VALUE(factory, librdf_query_factory, NULL);

  if(!factory) {
    LIBRDF_DEBUG1("No query factory given\n");
    return NULL;
  }
  
  query = LIBRDF_CALLOC(librdf_query*, 1, sizeof(*query));
  if(!query)
    return NULL;

  query->world=world;

  query->usage=1;

  query->context = LIBRDF_CALLOC(void*, 1, factory->context_length);
  if(!query->context) {
    librdf_free_query(query);
    return NULL;
  }
  
  query->factory=factory;
  
  if(factory->init(query, name, uri, query_string, base_uri)) {
    librdf_free_query(query);
    return NULL;
  }
  
  return query;
}


/**
 * librdf_free_query:
 * @query: #librdf_query object
 * 
 * Destructor - destroy a #librdf_query object.
 **/
void
librdf_free_query(librdf_query* query) 
{
  if(!query)
    return;
  
  if(--query->usage)
    return;
  
  if(query->factory)
    query->factory->terminate(query);

  if(query->context)
    LIBRDF_FREE(librdf_query_context, query->context);

  LIBRDF_FREE(librdf_query, query);
}


/* methods */


void
librdf_query_add_query_result(librdf_query *query,
                              librdf_query_results* query_results)
{
  query_results->next=query->results;
  query->results=query_results;
  /* add reference to ensure query lives as long as this runs */
  query->usage++;
}


void
librdf_query_remove_query_result(librdf_query *query,
                                 librdf_query_results* query_results)
{
  librdf_query_results *cur, *prev=NULL;
  for(cur = query->results; cur && cur != query_results; cur = cur->next)
    prev = cur;
  
  if(cur != NULL) {
    if(cur == query_results) {
      if(prev)
        prev->next = cur->next;
    }
    if(cur == query->results)
      query->results = cur->next;
  }

  /* remove reference and free if we are the last */
  librdf_free_query(query);
}


/**
 * librdf_query_execute:
 * @query: #librdf_query object
 * @model: model to operate query on
 *
 * Run the query on a model.
 * 
 * Runs the query against the (previously registered) model
 * and returns a #librdf_query_results for the result objects.
 *
 * A query can be executed again, on the same or another model, while
 * earlier results are in use.  With the Rasqal query languages, such as
 * "sparql", the result sets can be read and freed in any order.
 * In Rasqal 0.9.33, starting another query in the same world can change
 * NOW() in rows that have yet to be evaluated.
 * The "vsparql" query language does not support overlapping executions:
 * it logs an error and returns NULL until the earlier results are freed.
 *
 * Before Redland 1.0.18, executing a Rasqal query again made the earlier
 * results invalid.
 *
 * Return value:  #librdf_query_results or NULL on failure
 **/
librdf_query_results*
librdf_query_execute(librdf_query* query, librdf_model* model)
{
  librdf_query_results* results=NULL;
  
  LIBRDF_ASSERT_OBJECT_POINTER_RETURN_VALUE(query, librdf_query, NULL);
  LIBRDF_ASSERT_OBJECT_POINTER_RETURN_VALUE(model, librdf_model, NULL);

  if(query->factory->execute) {
    if((results=query->factory->execute(query, model)))
      librdf_query_add_query_result(query, results);
  }
  
  return results;
}


/**
 * librdf_query_get_limit:
 * @query: #librdf_query query object
 *
 * Get the query-specified limit on results.
 *
 * This is the limit given in the query on the number of results allowed.
 *
 * Return value: integer >=0 if a limit is given, otherwise <0
 **/
int
librdf_query_get_limit(librdf_query *query)
{
  if(query && query->factory->get_limit)
    return query->factory->get_limit(query);
  
  return -1;
}


/**
 * librdf_query_set_limit:
 * @query: #librdf_query query object
 * @limit: the limit on results, >=0 to set a limit, <0 to have no limit
 *
 * Set the query-specified limit on results.
 *
 * This is the limit given in the query on the number of results allowed.
 *
 * Set this before calling librdf_query_execute().  With the Rasqal query
 * languages it does not change results that already exist.
 *
 * Return value: non-0 on failure
 **/
int
librdf_query_set_limit(librdf_query *query, int limit)
{
  if(query && query->factory->set_limit) {
    query->factory->set_limit(query, limit);
    return 0;
  }

  return -1;
}


/**
 * librdf_query_get_offset:
 * @query: #librdf_query query object
 *
 * Get the query-specified offset on results.
 *
 * This is the offset given in the query on the number of results allowed.
 *
 * Return value: integer >=0 if a offset is given, otherwise <0
 **/
int
librdf_query_get_offset(librdf_query *query)
{
  if(query && query->factory->get_offset)
    return query->factory->get_offset(query);
  
  return -1;
}


/**
 * librdf_query_set_offset:
 * @query: #librdf_query query object
 * @offset: offset for results, >=0 to set an offset, <0 to have no offset
 *
 * Set the query-specified offset on results.
 *
 * This is the offset given in the query on the number of results allowed.
 *
 * Set this before calling librdf_query_execute().  With the Rasqal query
 * languages it does not change results that already exist.
 *
 * Return value: non-0 on failure
 **/
int
librdf_query_set_offset(librdf_query *query, int offset)
{
  if(query && query->factory->set_offset) {
    query->factory->set_offset(query, offset);
    return 0;
  }

  return -1;
}

#endif



/* TEST CODE */


#ifdef STANDALONE

#if defined(HAVE_MKSTEMP) && defined(HAVE_UNISTD_H)
#include <unistd.h>
#endif

/* one more prototype */
int main(int argc, char *argv[]);


#define DATA "@prefix ex: <http://example.org/> .\
ex:fido a ex:Dog ;\
        ex:label \"Fido\" .\
"
#define DATA_LANGUAGE "turtle"
#define DATA_BASE_URI "http://example.org/"
#define QUERY_STRING "SELECT ?x WHERE { ?x a ?y }"
#define QUERY_LANGUAGE "sparql"
#define VARIABLES_COUNT 1


/* Named graph tests: g1 has both statements but g2 has only the type */
#define GRAPH1_URI "http://example.org/g1"
#define GRAPH2_URI "http://example.org/g2"
#define GRAPH1_DATA "@prefix ex: <http://example.org/> .\
ex:a a ex:T ;\
     ex:p ex:b .\
"
#define GRAPH2_DATA "@prefix ex: <http://example.org/> .\
ex:a a ex:T .\
"
#define GRAPH_QUERY_PREFIX "PREFIX ex: <http://example.org/> "

typedef struct {
  const char* query_string;
  /* expected number of results */
  int count;
  /* expected URI of ?g in every result or NULL if not checked */
  const char* graph_uri;
} graph_query_test;

static const graph_query_test graph_query_tests[] = {
  /* These have a triple with no variables, that Rasqal looks up with the
   * triple_present method of the triples source.  It is first when GRAPH
   * has a variable, so that a graph without it has no partial match.
   */
  { "SELECT ?x WHERE { GRAPH ex:g1 { ?x a ex:T . ex:a ex:p ex:b } }",
    1, NULL },
  { "SELECT ?x WHERE { GRAPH ex:g2 { ?x a ex:T . ex:a ex:p ex:b } }",
    0, NULL },
  { "SELECT ?g ?x WHERE { GRAPH ?g { ex:a ex:p ex:b . ?x a ex:T } }",
    1, GRAPH1_URI },
  /* no GRAPH: matches statements in any graph */
  { "SELECT ?x WHERE { ?x ex:p ex:b . ex:a a ex:T }",
    1, NULL },
  { "SELECT ?x WHERE { ?x ex:p ex:b . ex:a a ex:None }",
    0, NULL },
#if defined(RASQAL_VERSION) && RASQAL_VERSION >= 934
  /* EXISTS and NOT EXISTS are not in the query syntax of Rasqal 0.9.33 */
  { "SELECT ?g ?x WHERE { GRAPH ?g { ?x a ex:T FILTER NOT EXISTS { ?x ex:p ex:b } } }",
    1, GRAPH2_URI },
  { "SELECT ?g ?x WHERE { GRAPH ?g { ?x a ex:T FILTER EXISTS { ?x ex:p ex:b } } }",
    1, GRAPH1_URI },
  { "SELECT ?x WHERE { ?x ex:p ex:b FILTER EXISTS { ?x a ex:T } }",
    1, NULL },
  { "SELECT ?x WHERE { ?x ex:p ex:b FILTER NOT EXISTS { ?x a ex:T } }",
    0, NULL },
  { "SELECT ?x WHERE { ?x ex:p ex:b FILTER NOT EXISTS { ?x a ex:None } }",
    1, NULL },
#endif
  { NULL, 0, NULL }
};


/* Add turtle content to a named graph.  Return non-0 on failure */
static int
add_graph(librdf_world* world, librdf_model* model, const char* graph_uri,
          const char* content)
{
  librdf_uri* base_uri = NULL;
  librdf_node* graph = NULL;
  librdf_parser* parser = NULL;
  librdf_stream* stream = NULL;
  int rc = 1;

  base_uri = librdf_new_uri(world, (const unsigned char*)DATA_BASE_URI);
  graph = librdf_new_node_from_uri_string(world,
                                          (const unsigned char*)graph_uri);
  parser = librdf_new_parser(world, DATA_LANGUAGE, NULL, NULL);
  if(base_uri && graph && parser)
    stream = librdf_parser_parse_string_as_stream(parser,
                                                  (const unsigned char*)content,
                                                  base_uri);
  if(stream) {
    rc = librdf_model_context_add_statements(model, graph, stream);
    librdf_free_stream(stream);
  }

  if(parser)
    librdf_free_parser(parser);
  if(graph)
    librdf_free_node(graph);
  if(base_uri)
    librdf_free_uri(base_uri);

  return rc;
}


/* Run one named graph query.  Return non-0 on failure */
static int
run_graph_query(librdf_world* world, librdf_model* model, const char* program,
                const graph_query_test* test)
{
  char query_string[256];
  librdf_query* query;
  librdf_query_results* results;
  int count = 0;
  int rc = 0;

  if(snprintf(query_string, sizeof(query_string), "%s%s", GRAPH_QUERY_PREFIX,
              test->query_string) >= (int)sizeof(query_string))
    return 1;

  query = librdf_new_query(world, QUERY_LANGUAGE, NULL,
                           (const unsigned char*)query_string, NULL);
  if(!query) {
    fprintf(stderr, "%s: Failed to create graph query '%s'\n", program,
            query_string);
    return 1;
  }

  results = librdf_model_query_execute(model, query);
  if(!results) {
    fprintf(stderr, "%s: Graph query '%s' failed\n", program, query_string);
    librdf_free_query(query);
    return 1;
  }

  while(!librdf_query_results_finished(results)) {
    count++;

    if(test->graph_uri) {
      librdf_node* node;
      librdf_uri* uri = NULL;

      node = librdf_query_results_get_binding_value_by_name(results, "g");
      if(node && librdf_node_is_resource(node))
        uri = librdf_node_get_uri(node);
      if(!uri || strcmp((const char*)librdf_uri_as_string(uri),
                        test->graph_uri)) {
        fprintf(stderr, "%s: Graph query '%s' returned graph %s, expected %s\n",
                program, query_string,
                uri ? (const char*)librdf_uri_as_string(uri) : "(none)",
                test->graph_uri);
        rc = 1;
      }
      if(node)
        librdf_free_node(node);
    }

    librdf_query_results_next(results);
  }

  if(count != test->count) {
    fprintf(stderr, "%s: Graph query '%s' returned %d results, expected %d\n",
            program, query_string, count, test->count);
    rc = 1;
  }

  librdf_free_query_results(results);
  librdf_free_query(query);

  return rc;
}


/* Return the number of named graph tests that failed */
static int
test_graph_queries(librdf_world* world, const char* program)
{
  librdf_storage* storage;
  librdf_model* model = NULL;
  int failures = 0;
  int i;

  fprintf(stdout, "%s: Querying named graphs\n", program);

  storage = librdf_new_storage(world, "memory", NULL, "contexts='yes'");
  if(storage)
    model = librdf_new_model(world, storage, NULL);

  if(!model ||
     add_graph(world, model, GRAPH1_URI, GRAPH1_DATA) ||
     add_graph(world, model, GRAPH2_URI, GRAPH2_DATA)) {
    fprintf(stderr, "%s: Failed to create model with named graphs\n", program);
    failures++;
  } else {
    for(i = 0; graph_query_tests[i].query_string; i++)
      failures += run_graph_query(world, model, program, &graph_query_tests[i]);
  }

  if(model)
    librdf_free_model(model);
  if(storage)
    librdf_free_storage(storage);

  return failures;
}


/* Overlapping execution tests: the models have different subjects and sizes,
 * and the query is a join so that it reads the model for every result.
 */
#define OVERLAP_A_PREFIX "http://example.org/a"
#define OVERLAP_A_COUNT 3
#define OVERLAP_A_DATA "@prefix ex: <http://example.org/> .\
ex:a1 a ex:T ; ex:p ex:o .\
ex:a2 a ex:T ; ex:p ex:o .\
ex:a3 a ex:T ; ex:p ex:o .\
"
#define OVERLAP_B_PREFIX "http://example.org/b"
#define OVERLAP_B_COUNT 2
#define OVERLAP_B_DATA "@prefix ex: <http://example.org/> .\
ex:b1 a ex:T ; ex:p ex:o .\
ex:b2 a ex:T ; ex:p ex:o .\
"
#define OVERLAP_WHERE "WHERE { ?x a ex:T . ?x ex:p ?y }"
#define OVERLAP_SELECT GRAPH_QUERY_PREFIX "SELECT ?x " OVERLAP_WHERE
#define OVERLAP_CONSTRUCT GRAPH_QUERY_PREFIX \
  "CONSTRUCT { ?x ex:q ?y } " OVERLAP_WHERE


static librdf_model*
new_overlap_model(librdf_world* world, const char* content)
{
  librdf_storage* storage;
  librdf_model* model = NULL;
  librdf_parser* parser = NULL;
  librdf_uri* base_uri = NULL;

  storage = librdf_new_storage(world, "memory", NULL, NULL);
  if(storage) {
    model = librdf_new_model(world, storage, NULL);
    /* the model has its own reference */
    librdf_free_storage(storage);
  }

  base_uri = librdf_new_uri(world, (const unsigned char*)DATA_BASE_URI);
  parser = librdf_new_parser(world, DATA_LANGUAGE, NULL, NULL);
  if(model &&
     (!base_uri || !parser ||
      librdf_parser_parse_string_into_model(parser,
                                            (const unsigned char*)content,
                                            base_uri, model))) {
    librdf_free_model(model);
    model = NULL;
  }

  if(parser)
    librdf_free_parser(parser);
  if(base_uri)
    librdf_free_uri(base_uri);

  return model;
}


static int
node_has_uri_prefix(librdf_node* node, const char* prefix)
{
  return node && librdf_node_is_resource(node) &&
         !strncmp((const char*)librdf_uri_as_string(librdf_node_get_uri(node)),
                  prefix, strlen(prefix));
}


/* Check that there are exactly count more results, all with ?x starting with
 * prefix, reading only the first max if it is not negative.
 * Return non-0 on failure
 */
static int
check_results(const char* program, const char* label,
              librdf_query_results* results, const char* prefix,
              int count, int max)
{
  int seen = 0;
  int rc = 0;

  if(!results) {
    fprintf(stderr, "%s: %s: no query results\n", program, label);
    return 1;
  }

  while((max < 0 || seen < max) && !librdf_query_results_finished(results)) {
    librdf_node* node;

    node = librdf_query_results_get_binding_value_by_name(results, "x");
    if(!node_has_uri_prefix(node, prefix)) {
      fprintf(stderr, "%s: %s: wrong value for result %d\n", program, label,
              seen);
      rc = 1;
    }
    if(node)
      librdf_free_node(node);

    seen++;
    librdf_query_results_next(results);
  }

  if(seen != count) {
    fprintf(stderr, "%s: %s: got %d results, expected %d\n", program, label,
            seen, count);
    rc = 1;
  }

  return rc;
}


/* Return the number of tests of executing a query again that failed */
static int
test_overlapping_queries(librdf_world* world, const char* program)
{
  librdf_model* model_a;
  librdf_model* model_b;
  librdf_query* query = NULL;
  librdf_query_results* first;
  librdf_query_results* second;
  librdf_stream* stream = NULL;
  int failures = 0;
  int count;

  fprintf(stdout, "%s: Executing a query again with live results\n", program);

  model_a = new_overlap_model(world, OVERLAP_A_DATA);
  model_b = new_overlap_model(world, OVERLAP_B_DATA);
  if(model_a && model_b)
    query = librdf_new_query(world, QUERY_LANGUAGE, NULL,
                             (const unsigned char*)OVERLAP_SELECT, NULL);
  if(!query) {
    fprintf(stderr, "%s: Failed to create overlapping query test\n", program);
    failures++;
    goto tidy;
  }

  /* Interleave reading results from two models */
  first = librdf_model_query_execute(model_a, query);
  failures += check_results(program, "first, start", first,
                            OVERLAP_A_PREFIX, 1, 1);
  second = librdf_model_query_execute(model_b, query);
  failures += check_results(program, "second, start", second,
                            OVERLAP_B_PREFIX, 1, 1);
  failures += check_results(program, "first, rest", first,
                            OVERLAP_A_PREFIX, OVERLAP_A_COUNT - 1, -1);
  /* Freeing the old results must not end the new ones */
  librdf_free_query_results(first);
  failures += check_results(program, "second, rest", second,
                            OVERLAP_B_PREFIX, OVERLAP_B_COUNT - 1, -1);

  /* Execute again with only the second results live, then free those first */
  first = librdf_model_query_execute(model_a, query);
  librdf_free_query_results(second);
  failures += check_results(program, "after freeing second", first,
                            OVERLAP_A_PREFIX, OVERLAP_A_COUNT, -1);
  librdf_free_query_results(first);

  /* A new limit or offset must only change later results */
  librdf_free_query(query);
  query = librdf_new_query(world, QUERY_LANGUAGE, NULL,
                           (const unsigned char*)OVERLAP_SELECT " ORDER BY ?x",
                           NULL);
  if(!query) {
    failures++;
    goto tidy;
  }
  first = librdf_model_query_execute(model_a, query);
  librdf_query_set_limit(query, 1);
  librdf_query_set_offset(query, 1);
  second = librdf_model_query_execute(model_b, query);
  if(librdf_query_get_limit(query) != 1 ||
     librdf_query_get_offset(query) != 1) {
    fprintf(stderr, "%s: query did not return the limit and offset set\n",
            program);
    failures++;
  }
  failures += check_results(program, "before limit", first,
                            OVERLAP_A_PREFIX, OVERLAP_A_COUNT, -1);
  failures += check_results(program, "with limit", second,
                            OVERLAP_B_PREFIX "2", 1, -1);
  librdf_free_query_results(first);
  librdf_free_query_results(second);

  librdf_query_set_limit(query, -1);
  librdf_query_set_offset(query, -1);

  /* Results must work after the query is freed */
  first = librdf_model_query_execute(model_a, query);
  second = librdf_model_query_execute(model_b, query);
  librdf_free_query(query);
  query = NULL;
  failures += check_results(program, "second, query freed", second,
                            OVERLAP_B_PREFIX, OVERLAP_B_COUNT, -1);
  librdf_free_query_results(second);
  failures += check_results(program, "first, query freed", first,
                            OVERLAP_A_PREFIX, OVERLAP_A_COUNT, -1);
  librdf_free_query_results(first);

  /* A stream must work after its results and query are freed */
  query = librdf_new_query(world, QUERY_LANGUAGE, NULL,
                           (const unsigned char*)OVERLAP_CONSTRUCT, NULL);
  first = query ? librdf_model_query_execute(model_a, query) : NULL;
  if(first)
    stream = librdf_query_results_as_stream(first);
  librdf_free_query_results(first);
  librdf_free_model(model_a);
  model_a = NULL;
  second = query ? librdf_model_query_execute(model_b, query) : NULL;
  librdf_free_model(model_b);
  model_b = NULL;
  if(!second)
    failures++;
  librdf_free_query_results(second);
  if(query)
    librdf_free_query(query);
  query = NULL;

  count = 0;
  while(stream && !librdf_stream_end(stream)) {
    librdf_statement* statement = librdf_stream_get_object(stream);

    if(!statement ||
       !node_has_uri_prefix(librdf_statement_get_subject(statement),
                            OVERLAP_A_PREFIX)) {
      fprintf(stderr, "%s: wrong statement %d in stream\n", program, count);
      failures++;
    }
    count++;
    librdf_stream_next(stream);
  }
  if(count != OVERLAP_A_COUNT) {
    fprintf(stderr, "%s: stream returned %d statements, expected %d\n",
            program, count, OVERLAP_A_COUNT);
    failures++;
  }
  if(stream)
    librdf_free_stream(stream);

  tidy:
  if(query)
    librdf_free_query(query);
  if(model_a)
    librdf_free_model(model_a);
  if(model_b)
    librdf_free_model(model_b);

  return failures;
}


/* A query factory with no results, to check how formatters are freed for
 * factories other than Rasqal, such as "vsparql", without needing a server.
 */
#define FORMATTER_TEST_LANGUAGE "formatter-test"

static int formatter_test_queries_freed = 0;
static int formatter_test_results_freed = 0;
static int formatter_test_formatters_freed = 0;

static int
formatter_test_init(librdf_query* query, const char* name, librdf_uri* uri,
                    const unsigned char* query_string, librdf_uri* base_uri)
{
  return 0;
}

static void
formatter_test_terminate(librdf_query* query)
{
  formatter_test_queries_freed++;
}

static librdf_query_results*
formatter_test_execute(librdf_query* query, librdf_model* model)
{
  librdf_query_results* results;

  results = LIBRDF_CALLOC(librdf_query_results*, 1, sizeof(*results));
  if(results)
    results->query = query;
  return results;
}

static void
formatter_test_free_results(librdf_query_results* results)
{
  formatter_test_results_freed++;
}

static librdf_query_results_formatter*
formatter_test_new_formatter(librdf_query_results* results, const char* name,
                             const char* mime_type, librdf_uri* format_uri)
{
  return LIBRDF_CALLOC(librdf_query_results_formatter*, 1,
                       sizeof(librdf_query_results_formatter));
}

static void
formatter_test_free_formatter(librdf_query_results_formatter* formatter)
{
  formatter_test_formatters_freed++;
  LIBRDF_FREE(librdf_query_results_formatter, formatter);
}

static void
formatter_test_register_factory(librdf_query_factory* factory)
{
  factory->context_length = 1;
  factory->init = formatter_test_init;
  factory->terminate = formatter_test_terminate;
  factory->execute = formatter_test_execute;
  factory->free_results = formatter_test_free_results;
  factory->new_results_formatter = formatter_test_new_formatter;
  factory->free_results_formatter = formatter_test_free_formatter;
}


/* Format results with a formatter.  Return non-0 on failure */
static int
write_results(librdf_world* world, librdf_query_results_formatter* formatter,
              librdf_query_results* results)
{
  raptor_iostream* iostr;
  void* string = NULL;
  size_t length = 0;
  int rc;

  iostr = raptor_new_iostream_to_string(librdf_world_get_raptor(world),
                                        &string, &length, NULL);
  if(!iostr)
    return 1;

  rc = librdf_query_results_formatter_write(iostr, formatter, results, NULL);
  raptor_free_iostream(iostr);
  if(!string || !length)
    rc = 1;
  if(string)
    raptor_free_memory(string);

  return rc;
}


/* Free formatters in either order relative to their results.  An
 * invalid read may only be seen with a memory checker.
 * Return the number of tests that failed
 */
static int
test_formatter_lifetime(librdf_world* world, const char* program)
{
  static const struct {
    const char* name;
    int write;
    int formatter_first;
  } cases[] = {
    { "xml", 1, 1 },
    { "xml", 0, 0 },
    { "xml", 1, 0 },
    /* The RDF/XML writer also has per-formatter state in Rasqal. */
    { "rdfxml", 0, 0 },
    { "rdfxml", 1, 0 },
    { NULL, 0, 0 }
  };
  librdf_model* model;
  librdf_query* query;
  librdf_query_results* results;
  librdf_query_results_formatter* formatter;
  int failures = 0;
  int i;

  fprintf(stdout, "%s: Freeing formatters before and after their results\n",
          program);

  model = new_overlap_model(world, OVERLAP_A_DATA);
  if(!model) {
    fprintf(stderr, "%s: Failed to create formatter test model\n", program);
    return 1;
  }

  for(i = 0; cases[i].name; i++) {
    const char* name = cases[i].name;

    query = librdf_new_query(world, QUERY_LANGUAGE, NULL,
                             (const unsigned char*)OVERLAP_SELECT, NULL);
    results = query ? librdf_model_query_execute(model, query) : NULL;
    formatter = results ?
      librdf_new_query_results_formatter2(results, name, NULL, NULL) : NULL;
    if(!formatter) {
      fprintf(stderr, "%s: Failed to create %s formatter\n", program, name);
      failures++;
    } else if(cases[i].write && write_results(world, formatter, results)) {
      fprintf(stderr, "%s: Failed to write results as %s\n", program, name);
      failures++;
    }

    if(cases[i].formatter_first)
      librdf_free_query_results_formatter(formatter);
    librdf_free_query_results(results);
    librdf_free_query(query);
    if(!cases[i].formatter_first)
      librdf_free_query_results_formatter(formatter);
  }

  librdf_query_register_factory(world, FORMATTER_TEST_LANGUAGE, NULL,
                                formatter_test_register_factory);
  query = librdf_new_query(world, FORMATTER_TEST_LANGUAGE, NULL,
                           (const unsigned char*)"", NULL);
  results = query ? librdf_model_query_execute(model, query) : NULL;
  formatter = results ?
    librdf_new_query_results_formatter2(results, NULL, NULL, NULL) : NULL;
  if(!formatter) {
    fprintf(stderr, "%s: Failed to create test factory formatter\n", program);
    failures++;
  }

  librdf_free_query_results(results);
  librdf_free_query(query);
  if(formatter_test_results_freed != 1 || formatter_test_queries_freed != 1) {
    fprintf(stderr, "%s: formatter kept its results or query\n", program);
    failures++;
  }
  librdf_free_query_results_formatter(formatter);
  if(formatter_test_formatters_freed != 1) {
    fprintf(stderr, "%s: formatter was not freed by its factory\n", program);
    failures++;
  }

  librdf_free_model(model);

  return failures;
}


int
main(int argc, char *argv[])
{
  librdf_query* query;
  librdf_query* query_copy;
  librdf_query_results* results;
  librdf_model* model;
  librdf_storage* storage;
  librdf_parser* parser;
  librdf_uri *uri;
  const char *program=librdf_basename((const char*)argv[0]);
  librdf_world *world;
  size_t string_length;
  unsigned char *string;
  const char *query_string=QUERY_STRING;
  int failures = 0;
  int i;
  
  world=librdf_new_world();
  librdf_world_open(world);
  
  /* list available query languages */
  fprintf(stdout, "%s: Enumerating query languages:\n", program);
  for (i = 0; 1; i++) {
    const raptor_syntax_description* desc = NULL;
    const char *name;
    const unsigned char *uri;
    
    desc = librdf_query_language_get_description(world, i);
    if (!desc)
      break;
      
    fprintf(stdout, " %s <%s>\n", desc->names[0], desc->uri_strings_count ? desc->uri_strings[0] : "");
  }

  /* create model and storage */
  if(1) {
    /* test in memory */
    storage = librdf_new_storage(world, NULL, NULL, NULL);
  } else {
    /* test on disk */
#ifdef HAVE_BDB_HASH
    storage = librdf_new_storage(world, "hashes", "test-query", "hash-type='bdb',dir='.',write='yes',new='yes',contexts='yes'");
#else
    storage = librdf_new_storage(world, "file", "test-query.rdf", NULL);
#endif
  }
  if(!storage) {
    fprintf(stderr, "%s: Failed to create new storage\n", program);
    return(1);
  }
  fprintf(stderr, "%s: Creating model\n", program);
  model=librdf_new_model(world, storage, NULL);
  if(!model) {
    fprintf(stderr, "%s: Failed to create new model\n", program);
    return(1);
  }

  /* read the example data in */
  uri=librdf_new_uri(world, (const unsigned char*)DATA_BASE_URI);
  parser=librdf_new_parser(world, DATA_LANGUAGE, NULL, NULL);
  librdf_parser_parse_string_into_model(parser, (const unsigned char*)DATA,
                                        uri, model);
  librdf_free_parser(parser);
  librdf_free_uri(uri);


  fprintf(stdout, "%s: Creating query\n", program);
  query=librdf_new_query(world, QUERY_LANGUAGE,
                         NULL, (const unsigned char*)query_string, NULL);
  if(!query) {
    fprintf(stderr, "%s: Failed to create new query\n", program);
    return(1);
  }

  /* Copying a query may not be supported, but must not end the program */
  fprintf(stdout, "%s: Copying query\n", program);
  query_copy = librdf_new_query_from_query(query);
  if(query_copy)
    librdf_free_query(query_copy);

  /* do the query */
  if(!(results=librdf_model_query_execute(model, query))) {
    fprintf(stderr, "%s: Query of model with '%s' failed\n", 
            program, query_string);
    return 1;
  }

  /* print the results */
  while(!librdf_query_results_finished(results)) {
    const char **names=NULL;
    librdf_node* values[VARIABLES_COUNT];
    
    if(librdf_query_results_get_bindings(results, &names, values))
      break;
    
    fputs("result: [", stdout);
    if(names) {
      int i;
      int count = librdf_query_results_get_bindings_count(results);
      
      for(i = 0; i < count; i++) {
        fprintf(stdout, "%s=", names[i]);
        if(values[i]) {
          librdf_node_print(values[i], stdout);
          librdf_free_node(values[i]);
        } else
          fputs("NULL", stdout);
        if(names[i+1])
          fputs(", ", stdout);
      }
    }
    fputs("]\n", stdout);
    
    librdf_query_results_next(results);
  }
  
  fprintf(stdout, "%s: Query returned %d results\n", program, 
          librdf_query_results_get_count(results));

  librdf_free_query_results(results);


  fprintf(stdout, "%s: Executing a second time\n", program);
  if(!(results=librdf_model_query_execute(model, query))) {
    fprintf(stderr, "%s: Second query of model with '%s' failed\n", 
            program, query_string);
    return 1;
  }

  string_length=0;

  string = librdf_query_results_to_counted_string2(results, 
                                                   "xml", NULL, NULL,
                                                   NULL, &string_length);
  fprintf(stdout, "%s: Got query results string of length %d\n", program,
          (int)string_length);

  librdf_free_memory(string);
  
  librdf_free_query_results(results);


#if defined(HAVE_MKSTEMP) && defined(HAVE_UNISTD_H)
  /* The filename must not be passed to the formatter as a format name. */
  {
    char filename[] = "rdf_query_test.XXXXXX";
    int fd = mkstemp(filename);
    if(fd < 0)
      return 1;
    close(fd);
    results = librdf_model_query_execute(model, query);
    if(!results || librdf_query_results_to_file2(results, filename,
                                                 NULL, NULL, NULL)) {
      fprintf(stderr, "%s: Failed to write query results to a file\n", program);
      failures++;
    }
    if(results)
      librdf_free_query_results(results);
    remove(filename);
  }
#endif

  fprintf(stdout, "%s: Freeing query\n", program);
  librdf_free_query(query);

  librdf_free_model(model);
  librdf_free_storage(storage);

  failures += test_graph_queries(world, program);
  failures += test_overlapping_queries(world, program);
  failures += test_formatter_lifetime(world, program);

  librdf_free_world(world);

  return failures ? 1 : 0;
}

#endif
