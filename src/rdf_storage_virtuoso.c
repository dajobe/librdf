/* -*- Mode: c; c-basic-offset: 2 -*-
 *
 * rdf_storage_virtuoso.c - RDF Storage using Virtuoso interface definition
 *
 * Copyright (C) 2008, Openlink Software http://www.openlinksw.com/
 *
 * Based in part on rdf_storage_mysql
 *
 * Copyright (C) 2000-2010, David Beckett http://www.dajobe.org/
 * Copyright (C) 2000-2005, University of Bristol, UK http://www.bristol.ac.uk/
 *
 * This package is Free Software and part of Redland http://librdf.org/
 *
 * It is licensed under the following three licenses as alternatives:
 *   1. GNU Lesser General Public License(LGPL) V2.1 or any newer version
 *   2. GNU General Public License(GPL) V2 or any newer version
 *   3. Apache License, V2.0 or any newer version
 *
 * You may not use this file except in compliance with at least one of
 * the above three licenses.
 *
 * See LICENSE.html or LICENSE.txt at the top of this package for the
 * complete terms and further detail along with the license texts for
 * the licenses in COPYING.LIB, COPYING and LICENSE-2.0.txt respectively.
 *
 */

#ifdef HAVE_CONFIG_H
#include <rdf_config.h>
#endif

#ifdef WIN32
#include <win32_rdf_config.h>
#include <config-win.h>
#include <winsock.h>
#include <assert.h>
#endif

#include <stdio.h>
#include <string.h>
#include <limits.h>
#ifdef HAVE_STDLIB_H
#include <stdlib.h>
#endif
#ifdef HAVE_TIME_H
#include <time.h>
#endif
#include <sys/types.h>

#include <redland.h>
#include <rdf_types.h>

#if defined(__APPLE__)
/* Ignore /usr/include/sql.h deprecated warnings on OSX 10.8 */
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif

/* Virtuoso specific */
#include <sql.h>
#include <sqlext.h>

/*#define VIRTUOSO_STORAGE_DEBUG 1*/

#include <rdf_storage_virtuoso_internal.h>


static int librdf_storage_virtuoso_init(librdf_storage* storage, const char *name, librdf_hash* options);

static void librdf_storage_virtuoso_terminate(librdf_storage* storage);
static int librdf_storage_virtuoso_open(librdf_storage* storage, librdf_model* model);
static int librdf_storage_virtuoso_close(librdf_storage* storage);
static int librdf_storage_virtuoso_sync(librdf_storage* storage);
static int librdf_storage_virtuoso_size(librdf_storage* storage);
static int librdf_storage_virtuoso_add_statement(librdf_storage* storage,librdf_statement* statement);
static int librdf_storage_virtuoso_add_statements(librdf_storage* storage, librdf_stream* statement_stream);
static int librdf_storage_virtuoso_remove_statement(librdf_storage* storage, librdf_statement* statement);
static int librdf_storage_virtuoso_contains_statement(librdf_storage* storage, librdf_statement* statement);
static int librdf_storage_virtuoso_context_contains_statement(librdf_storage* storage, librdf_node* context_node, librdf_statement* statement);
static int librdf_storage_virtuoso_start_bulk(librdf_storage* storage);
static int librdf_storage_virtuoso_stop_bulk(librdf_storage* storage);

static librdf_stream* librdf_storage_virtuoso_serialise(librdf_storage* storage);
static librdf_stream* librdf_storage_virtuoso_find_statements(librdf_storage* storage, librdf_statement* statement);
static librdf_stream* librdf_storage_virtuoso_find_statements_with_options(librdf_storage* storage, librdf_statement* statement, librdf_node* context_node, librdf_hash* options);

/* context functions */
static int librdf_storage_virtuoso_context_add_statement(librdf_storage* storage, librdf_node* context_node, librdf_statement* statement);
static int librdf_storage_virtuoso_context_add_statements(librdf_storage* storage, librdf_node* context_node, librdf_stream* statement_stream);
static int librdf_storage_virtuoso_context_remove_statement(librdf_storage* storage, librdf_node* context_node, librdf_statement* statement);
static int librdf_storage_virtuoso_context_remove_statements(librdf_storage* storage, librdf_node* context_node);
static librdf_stream* librdf_storage_virtuoso_context_serialise(librdf_storage* storage, librdf_node* context_node);
static librdf_stream* librdf_storage_virtuoso_find_statements_in_context(librdf_storage* storage, librdf_statement* statement, librdf_node* context_node);
static librdf_iterator* librdf_storage_virtuoso_get_contexts(librdf_storage* storage);

static void librdf_storage_virtuoso_register_factory(librdf_storage_factory *factory);

static librdf_node* librdf_storage_virtuoso_get_feature(librdf_storage* storage, librdf_uri* feature);

static int librdf_storage_virtuoso_transaction_start(librdf_storage* storage);

static int librdf_storage_virtuoso_transaction_start_with_handle(librdf_storage* storage, void* handle);
static int librdf_storage_virtuoso_transaction_commit(librdf_storage* storage);

static int librdf_storage_virtuoso_transaction_rollback(librdf_storage* storage);

static void* librdf_storage_virtuoso_transaction_get_handle(librdf_storage* storage);

static int librdf_storage_virtuoso_context_add_statement_helper(librdf_storage* storage, librdf_node* context_node, librdf_statement* statement);
static int librdf_storage_virtuoso_connection_ended(librdf_storage* storage, librdf_storage_virtuoso_connection *handle);
static void librdf_storage_virtuoso_remember_literal_type(librdf_storage* storage, librdf_hash** hash, librdf_hash_datum* key, librdf_hash_datum* value);
static void librdf_storage_virtuoso_forget_literal_types(librdf_storage_virtuoso_instance* context);
static void librdf_storage_virtuoso_retry_literal_types(librdf_storage_virtuoso_instance* context);
static int librdf_storage_virtuoso_register_literal_type(librdf_storage* storage, librdf_storage_virtuoso_connection *handle, librdf_node* node);
static void librdf_storage_virtuoso_release_handle(librdf_storage* storage, librdf_storage_virtuoso_connection *handle);
static int librdf_storage_virtuoso_set_autocommit(librdf_storage* storage, librdf_storage_virtuoso_connection *handle, SQLUINTEGER mode);

#ifdef MODULAR_LIBRDF
void librdf_storage_module_register_factory(librdf_world *world);
#endif


#ifdef SIGPIPE
/*
 * Virtuoso's driver writes to the server in many calls, even in those that
 * free a statement or close a connection.  If the server is gone, this raises
 * SIGPIPE, which by default ends the program.  The functions below hold the
 * signal back during a call and then discard it.  The internal header makes
 * all calls use them.  (SQLFetch)() is the function of the ODBC library.
 *
 * Linux sends the signal to the thread that writes.  macOS sends it to the
 * whole program, so another thread can still get it there.
 */

typedef struct {
  sigset_t mask;
  int failed;
  int pending;
} librdf_virtuoso_sigpipe;


/* An older glibc has pthread_sigmask() only in libpthread.  On Linux, this
 * also changes only the mask of the thread that calls it. */
#ifndef HAVE_PTHREAD_SIGMASK
#define pthread_sigmask sigprocmask
#endif


static int
librdf_virtuoso_sigpipe_pending(void)
{
  sigset_t pending;

  return !sigpending(&pending) && sigismember(&pending, SIGPIPE) == 1;
}


static void
librdf_virtuoso_hold_sigpipe(librdf_virtuoso_sigpipe* held)
{
  sigset_t set;

  sigemptyset(&set);
  sigaddset(&set, SIGPIPE);
  held->failed = pthread_sigmask(SIG_BLOCK, &set, &held->mask);
  /* The program can have one waiting only if it blocks the signal itself */
  held->pending = !held->failed && sigismember(&held->mask, SIGPIPE) == 1 &&
                  librdf_virtuoso_sigpipe_pending();
}


static void
librdf_virtuoso_release_sigpipe(librdf_virtuoso_sigpipe* held)
{
  if(held->failed)
    return;

  if(!held->pending && librdf_virtuoso_sigpipe_pending()) {
    sigset_t set;
#ifdef HAVE_SIGTIMEDWAIT
    struct timespec no_time = { 0, 0 };
#else
    int sig;
#endif

    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    /* This can be one that was sent to the whole program.  That has to stay,
     * and another thread can take it at any time.  So send one to this thread.
     * On Linux, it becomes one with that of the driver, and is taken before
     * the other.  On macOS, all of them become one, so the other is lost. */
    raise(SIGPIPE);
    /* If another thread just made the program ignore the signal, there can be
     * none to take.  sigwait() then does not return, but some systems, such as
     * macOS, do not have sigtimedwait(). */
#ifdef HAVE_SIGTIMEDWAIT
    sigtimedwait(&set, NULL, &no_time);
#else
    sigwait(&set, &sig);
#endif
  }
  pthread_sigmask(SIG_SETMASK, &held->mask, NULL);
}


#define LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE(call) \
  librdf_virtuoso_sigpipe held; \
  SQLRETURN rc; \
  librdf_virtuoso_hold_sigpipe(&held); \
  rc = call; \
  librdf_virtuoso_release_sigpipe(&held); \
  return rc


SQLRETURN
librdf_virtuoso_driver_connect(SQLHDBC hdbc, SQLHWND window, SQLCHAR* in,
                               SQLSMALLINT in_length, SQLCHAR* out,
                               SQLSMALLINT out_size, SQLSMALLINT* out_length,
                               SQLUSMALLINT completion)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLDriverConnect)(hdbc, window, in,
                                                     in_length, out, out_size,
                                                     out_length, completion));
}


SQLRETURN
librdf_virtuoso_set_connect_attr(SQLHDBC hdbc, SQLINTEGER attribute,
                                 SQLPOINTER value, SQLINTEGER length)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLSetConnectAttr)(hdbc, attribute, value,
                                                      length));
}


SQLRETURN
librdf_virtuoso_exec_direct(SQLHSTMT hstmt, SQLCHAR* text, SQLINTEGER length)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLExecDirect)(hstmt, text, length));
}


SQLRETURN
librdf_virtuoso_fetch(SQLHSTMT hstmt)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLFetch)(hstmt));
}


SQLRETURN
librdf_virtuoso_close_cursor(SQLHSTMT hstmt)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLCloseCursor)(hstmt));
}


SQLRETURN
librdf_virtuoso_free_stmt(SQLHSTMT hstmt, SQLUSMALLINT option)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLFreeStmt)(hstmt, option));
}


SQLRETURN
librdf_virtuoso_free_handle(SQLSMALLINT type, SQLHANDLE handle)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLFreeHandle)(type, handle));
}


SQLRETURN
librdf_virtuoso_end_tran(SQLSMALLINT type, SQLHANDLE handle,
                         SQLSMALLINT completion)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLEndTran)(type, handle, completion));
}


SQLRETURN
librdf_virtuoso_disconnect(SQLHDBC hdbc)
{
  LIBRDF_VIRTUOSO_WITHOUT_SIGPIPE((SQLDisconnect)(hdbc));
}
#endif


/*
 * Report any pending Virtuoso SQL errors to redland error logging mechanism
 */
void
librdf_virtuoso_odbc_errors(const char *where, librdf_world *world,
                            librdf_storage_virtuoso_connection *handle,
                            SQLSMALLINT type, librdf_log_facility facility)
{
  SQLCHAR buf[512], state[6];
  SQLHANDLE h;
  SQLSMALLINT rec;
  SQLRETURN rc;
  librdf_storage_virtuoso_connection *connection;

  h = type == SQL_HANDLE_STMT ? handle->hstmt :
      type == SQL_HANDLE_DBC ? handle->hdbc : handle->henv;
  connection = LIBRDF_VIRTUOSO_CONNECTION_OF(handle);
  for(rec = 1; ; rec++) {
    const char *msg = (const char*)buf;
    const char *code = (const char*)state;
    int ended = connection->broken;
    rc = SQLGetDiagRec(type, h, rec, state, NULL, buf, sizeof(buf), NULL);
    if(!SQL_SUCCEEDED(rc))
      break;

    /* Virtuoso prefixes server error IDs with bracketed component names. */
    while(*msg == '[') {
      const char *end = strchr(msg, ']');
      if(!end)
        break;
      msg = end + 1;
    }
    while(*msg == ' ')
      msg++;

    /* Class 40 includes unknown completion.  In either case it is
     * unsafe to commit subsequent work as the original transaction. */
    if(!strncmp(code, "40", 2) || !strcmp(code, "25S03") ||
       !strcmp(code, "08U01") || !strcmp(code, "08C02") ||
       (!strcmp(code, "23000") && !strncmp(msg, "SR175:", 6)) ||
       ((!strcmp(code, "S1T00") || !strcmp(code, "HYT00")) &&
        (!strncmp(msg, "SR171:", 6) || !strncmp(msg, "SR325:", 6))))
      connection->transaction_aborted = ended = 1;

    /* ODBC 40003 means the connection failed.  Virtuoso also uses it
     * with SR173 for a transaction aborted by an out-of-disk error. */
    if((!strcmp(code, "40003") && strncmp(msg, "SR173:", 6)) ||
       !strcmp(code, "08S01") || !strcmp(code, "08006") ||
       !strcmp(code, "08007") || !strcmp(code, "08003") || !strcmp(code, "25S01") ||
       !strcmp(code, "HY117") || !strcmp(code, "HYT01") ||
       !strncmp(msg, "CL066:", 6))
      connection->broken = ended = 1;

    if(!connection->quiet || (connection->quiet == 1 && ended))
      librdf_log(world, 0, LIBRDF_LOG_ERROR, facility, NULL,
                 "Virtuoso %s failed [%s] %s", where, state, buf);
  }

  if(rec == 1 && (!connection->quiet ||
                  (connection->quiet == 1 && connection->broken)))
    librdf_log(world, 0, LIBRDF_LOG_ERROR, facility, NULL,
               "Virtuoso %s failed without a reason", where);
}


static void
rdf_virtuoso_ODBC_Errors(const char *where, librdf_world *world,
                         librdf_storage_virtuoso_connection *handle)
{
  librdf_virtuoso_odbc_errors(where, world, handle, SQL_HANDLE_STMT,
                              LIBRDF_FROM_STORAGE);
}


/*
 * vGetDataCHAR:
 * @world: redland world
 * @handle: virtoso storage connection handle
 * @col: column number
 * @is_null: pointer to NULL flag to set
 *
 * INTERNAL - Get the string value of the given column in current result row
 *
 * Return value: string value or NULL on failure or SQL NULL
 * value. SQL NULLness is distinguished from error by the *is_null
 * being non-0.
 */
static char*
vGetDataCHAR(librdf_world *world, librdf_storage_virtuoso_connection *handle,
             int col, int *is_null)
{
  int rc;
  SQLLEN len;
  SQLCHAR buf[255];

  *is_null = 0;

  rc = SQLGetData(handle->hstmt, LIBRDF_GOOD_CAST(SQLUSMALLINT, col),
                  SQL_C_CHAR, buf, 0, &len);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLGetData()", world, handle);
    return NULL;
  }

  if(len == SQL_NULL_DATA) {
    *is_null = 1;
    return NULL;
  } else {
    char *pLongData = NULL;
    SQLLEN bufsize = len + 4;

    pLongData = LIBRDF_MALLOC(char*, LIBRDF_GOOD_CAST(size_t, bufsize));
    if(pLongData == NULL) {
      librdf_log(world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL, 
                 "Not enough memory to allocate resultset element");
      return NULL;
    }

    if(len == 0) {
      pLongData[0]='\0';
    } else {
      rc = SQLGetData(handle->hstmt, col, SQL_C_CHAR, pLongData, bufsize, &len);
      if(!SQL_SUCCEEDED(rc)) {
        LIBRDF_FREE(char*, pLongData);
        rdf_virtuoso_ODBC_Errors("SQLGetData()", world, handle);
        return NULL;
      }
    }
    return pLongData;
  }
}


/*
 * vGetDataINT:
 * @world: redland world
 * @handle: virtoso storage connection handle
 * @col: column number
 * @is_null: pointer to NULL flag to set
 * @val: pointer to store integer value
 *
 * INTERNAL - Get the integer value of the given column in current result row
 *
 * Return value: 0 on success or < 0 on failure.  SQL NULLness is
 * distinguished from error by the *is_null being non-0.
 */
static int
vGetDataINT(librdf_world *world, librdf_storage_virtuoso_connection *handle,
            int col, int *is_null, int *val)
{
  int rc;
  SQLLEN len;
  /* Older Virtuoso drivers write a C long even for a four-byte target. */
  union {
    SQLINTEGER integer;
    long native_long;
  } data;

  *is_null = 0;

  rc = SQLGetData(handle->hstmt, col, SQL_C_LONG, &data, sizeof(data.integer), &len);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLGetData()", world, handle);
    return -1;
  }

  if(len == SQL_NULL_DATA) {
    *is_null = 1;
    return 0;
  }

  if(len == sizeof(data.integer))
    *val = (int)data.integer;
  else if(len == sizeof(data.native_long) &&
          data.native_long >= INT_MIN && data.native_long <= INT_MAX)
    *val = (int)data.native_long;
  else
    return -1;
  return 0;
}


/*
 * librdf_storage_virtuoso_relax_isolation:
 * @handle: connection handle
 *
 * INTERNAL - Set read committed isolation if a stricter level is set
 *
 * Use this to read the tables of datatypes and languages.  At a stricter
 * level, such as the default in version 6, a transaction keeps a lock on the
 * rows that it reads.  Then no other connection can add a name next to one
 * of them until the transaction ends.
 *
 * Return value: level for librdf_storage_virtuoso_restore_isolation()
 **/
static SQLULEN
librdf_storage_virtuoso_relax_isolation(librdf_storage_virtuoso_connection *handle)
{
  /* Virtuoso's driver writes a SQLULEN */
  SQLULEN isolation = 0;

  if(!SQL_SUCCEEDED(SQLGetConnectAttr(handle->hdbc, SQL_ATTR_TXN_ISOLATION,
                                      &isolation, SQL_IS_UINTEGER, NULL)) ||
     isolation <= SQL_TXN_READ_COMMITTED ||
     !SQL_SUCCEEDED(SQLSetConnectAttr(handle->hdbc, SQL_ATTR_TXN_ISOLATION,
                                      (SQLPOINTER)SQL_TXN_READ_COMMITTED,
                                      SQL_IS_UINTEGER)))
    return 0;

  return isolation;
}


static void
librdf_storage_virtuoso_restore_isolation(librdf_world *world,
                                          librdf_storage_virtuoso_connection *handle,
                                          SQLULEN isolation)
{
  if(isolation &&
     !SQL_SUCCEEDED(SQLSetConnectAttr(handle->hdbc, SQL_ATTR_TXN_ISOLATION,
                                      (SQLPOINTER)isolation, SQL_IS_UINTEGER))) {
    librdf_virtuoso_odbc_errors("SQLSetConnectAttr(SQL_ATTR_TXN_ISOLATION)",
                                world, handle, SQL_HANDLE_DBC,
                                LIBRDF_FROM_STORAGE);
    LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->broken = 1;
  }
}


/*
 * rdf_lang2string:
 * @storage: storage object
 * @handle: virtoso storage connection handle
 * @key: language ID key
 * @failed: set to non-0 if the lookup fails, and not if there is none
 *
 * INTERNAL - turn an rdf_language ID into a language string
 *
 * Return value: new language string or NULL on failure.
 */
static char*
rdf_lang2string(librdf_storage *storage,
                librdf_storage_virtuoso_connection *handle, short key,
                int *failed)
{
  librdf_world *world = storage->world;
  librdf_storage_virtuoso_instance *context;
  char *val = NULL;
  char query[]="select RL_ID from DB.DBA.RDF_LANGUAGE where RL_TWOBYTE=?";
  int rc;
  HSTMT hstmt;
  SQLULEN isolation = 0;
  SQLLEN m_ind = 0;

  librdf_hash_datum hd_key, hd_value;
  librdf_hash_datum* old_value;

  hd_key.data = &key;
  hd_key.size = sizeof(short);

  context = (librdf_storage_virtuoso_instance*)storage->instance;
  old_value = context->h_lang ? librdf_hash_get_one(context->h_lang, &hd_key) :
                                NULL;
  if(old_value) {
    /* the value is a copy that the caller now owns */
    val = (char*)old_value->data;
    old_value->data = NULL;
    librdf_free_hash_datum(old_value);
  }

  if(val)
    return val;

  hstmt = handle->hstmt;

  rc = SQLAllocHandle(SQL_HANDLE_STMT, handle->hdbc, &handle->hstmt);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLAllocHandle(hstmt)", world, handle,
                                SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    handle->hstmt = hstmt;
    *failed = 1;
    return NULL;
  }

  rc = SQLBindParameter(handle->hstmt, 1, SQL_PARAM_INPUT, SQL_C_SSHORT,
                        SQL_SMALLINT, 0, 0, &key, 0, &m_ind);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLBindParameter()", world, handle);
    *failed = 1;
    goto end;
  }

  isolation = librdf_storage_virtuoso_relax_isolation(handle);
  rc = SQLExecDirect(handle->hstmt,(UCHAR *) query, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", world, handle);
    *failed = 1;
    goto end;
  }

  rc = SQLFetch(handle->hstmt);
  if(SQL_SUCCEEDED(rc)) {
    int is_null;
    val = vGetDataCHAR(world, handle, 1, &is_null);
    if(!val) {
      if(!is_null)
        *failed = 1;
      goto end;
    }
    hd_value.data = val;
    hd_value.size = strlen(val) + 1; /* keep the terminating NUL */
    librdf_storage_virtuoso_remember_literal_type(storage, &context->h_lang,
                                                  &hd_key, &hd_value);
  } else if(rc != SQL_NO_DATA_FOUND) {
    rdf_virtuoso_ODBC_Errors("SQLFetch()", world, handle);
    *failed = 1;
  }

end:
  SQLCloseCursor(handle->hstmt);
  SQLFreeHandle(SQL_HANDLE_STMT, handle->hstmt);
  librdf_storage_virtuoso_restore_isolation(world, handle, isolation);
  handle->hstmt = hstmt;

  return val;
}


/*
 * rdf_type2string:
 * @storage: storage object
 * @handle: virtoso storage connection handle
 * @key: type ID key
 * @failed: set to non-0 if the lookup fails, and not if there is none
 *
 * INTERNAL - turn an rdf_type ID into a URI string
 *
 * Return value: new type URI string or NULL on failure.
 */
static char*
rdf_type2string(librdf_storage *storage,
                librdf_storage_virtuoso_connection *handle, short key,
                int *failed)
{
  librdf_world *world = storage->world;
  librdf_storage_virtuoso_instance *context;
  char *val = NULL;
  char query[] = "select RDT_QNAME from DB.DBA.RDF_DATATYPE where RDT_TWOBYTE=?";
  int rc;
  HSTMT hstmt;
  SQLULEN isolation = 0;
  SQLLEN m_ind = 0;

  librdf_hash_datum hd_key, hd_value;
  librdf_hash_datum* old_value;

  hd_key.data = &key;
  hd_key.size = sizeof(short);

  context = (librdf_storage_virtuoso_instance*)storage->instance;
  old_value = context->h_type ? librdf_hash_get_one(context->h_type, &hd_key) :
                                NULL;
  if(old_value) {
    /* the value is a copy that the caller now owns */
    val = (char*)old_value->data;
    old_value->data = NULL;
    librdf_free_hash_datum(old_value);
  }

  if(val)
    return val;

  hstmt = handle->hstmt;

  rc = SQLAllocHandle(SQL_HANDLE_STMT, handle->hdbc, &handle->hstmt);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLAllocHandle(hstmt)", world, handle,
                                SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    handle->hstmt = hstmt;
    *failed = 1;
    return NULL;
  }

  rc = SQLBindParameter(handle->hstmt, 1, SQL_PARAM_INPUT, SQL_C_SSHORT,
                        SQL_SMALLINT, 0, 0, &key, 0, &m_ind);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLBindParameter()", world, handle);
    *failed = 1;
    goto end;
  }

  isolation = librdf_storage_virtuoso_relax_isolation(handle);
  rc = SQLExecDirect(handle->hstmt,(UCHAR *) query, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", world, handle);
    *failed = 1;
    goto end;
  }

  rc = SQLFetch(handle->hstmt);
  if(SQL_SUCCEEDED(rc)) {
    int is_null;
    val = vGetDataCHAR(world, handle, 1, &is_null);
    if(!val) {
      if(!is_null)
        *failed = 1;
      goto end;
    }
    hd_value.data = val;
    hd_value.size = strlen(val) + 1; /* keep the terminating NUL */
    librdf_storage_virtuoso_remember_literal_type(storage, &context->h_type,
                                                  &hd_key, &hd_value);
  } else if(rc != SQL_NO_DATA_FOUND) {
    rdf_virtuoso_ODBC_Errors("SQLFetch()", world, handle);
    *failed = 1;
  }

end:
  SQLCloseCursor(handle->hstmt);
  SQLFreeHandle(SQL_HANDLE_STMT, handle->hstmt);
  librdf_storage_virtuoso_restore_isolation(world, handle, isolation);
  handle->hstmt = hstmt;

  return val;
}


/*
 * rdf2node:
 * @storage: storage object
 * @handle: virtoso storage connection handle
 * @col: column
 * @data: data at column
 *
 * INTERNAL - turn result data from a column cell into an #librdf_node
 *
 * Return value: node or NULL on failure.
 */
static librdf_node*
rdf2node(librdf_storage *storage, librdf_storage_virtuoso_connection *handle,
         int col, char *data)
{
  librdf_node *node = NULL;
#if 0
#ifdef SQL_DESC_COL_LITERAL_LANG
  SQLCHAR langbuf[100];
  SQLINTEGER lang_len = 0;
#endif
#ifdef SQL_DESC_COL_LITERAL_TYPE
  SQLCHAR typebuff[100];
  SQLINTEGER type_len = 0;
#endif
#else
  short l_lang;
  short l_type;
#endif
  SQLHDESC hdesc = NULL;
  librdf_uri *u_type = NULL;
  int dvtype = 0;
  int dv_dt_type = 0;
  int flag = 0;
  int rc;

  /* Get row descriptor for this statement */
  rc = SQLGetStmtAttr(handle->hstmt, SQL_ATTR_IMP_ROW_DESC, &hdesc,
                      SQL_IS_POINTER, NULL);
  if(!SQL_SUCCEEDED(rc))
    goto no_type;

  /* Get datatype of column 'col' in row */
  rc = SQLGetDescField(hdesc, col, SQL_DESC_COL_DV_TYPE, &dvtype, 
                       SQL_IS_INTEGER, NULL);
  if(!SQL_SUCCEEDED(rc))
    goto no_type;

  /* Try to get timestamp / date / time / datetime value for column 'col' */
  rc = SQLGetDescField(hdesc, col, SQL_DESC_COL_DT_DT_TYPE, &dv_dt_type,
                       SQL_IS_INTEGER, NULL);
  if(!SQL_SUCCEEDED(rc))
    goto no_type;

  /* FIXME Should be converted to these:
   *   SQL_DESC_COL_LITERAL_LANG and SQL_DESC_COL_LITERAL_TYPE
   *
   * The docs says about SQL_DESC_COL_LITERAL_ATTR:
   *   "This call is deprecated in favor of using the
   *    SQL_DESC_COL_LITERAL_LANG and SQL_DESC_LITERAL_TYPE options
   *    of SQLGetDescField which caches these lookups to speed up
   *    describe operations."
   * -- http://docs.openlinksw.com/virtuoso/odbcimplementation.html
   *
   * instead of doing the lookup here then rdf_type2string() and
   * rdf_lang2string() on the decoded flags.
   */
#if 0
#ifdef SQL_DESC_COL_LITERAL_LANG
    rc = SQLGetDescField(hdesc, colNum, SQL_DESC_COL_LITERAL_LANG, langbuf,
                         sizeof(langbuf), &lang_len);
  if(!SQL_SUCCEEDED(rc))
     return NULL;
#endif
#ifdef SQL_DESC_COL_LITERAL_TYPE
    rc = SQLGetDescField(hdesc, colNum, SQL_DESC_COL_LITERAL_TYPE, typebuf,
                         sizeof(typebuff), &type_len);
  if(!SQL_SUCCEEDED(rc))
     return NULL;
#endif
#else
  /* Get RDF literal attributes flags */
  rc = SQLGetDescField(hdesc, col, SQL_DESC_COL_LITERAL_ATTR, &flag,
                       SQL_IS_INTEGER, NULL);
  if(!SQL_SUCCEEDED(rc))
    goto no_type;

  /* literal language ID (16 bits) */
  l_lang = (short)((flag >> 16) & 0xFFFF);
  /* literal datatype ID (16 bits) */
  l_type = (short)(flag & 0xFFFF);
#endif

  rc = SQLGetDescField(hdesc, col, SQL_DESC_COL_BOX_FLAGS, &flag,
                       SQL_IS_INTEGER, NULL);
  if(!SQL_SUCCEEDED(rc))
    goto no_type;

  switch(dvtype) {
    case VIRTUOSO_DV_STRING:
      if(flag) {
        if(!strncmp((char*)data, "_:", 2)) {
          node = librdf_new_node_from_blank_identifier(storage->world,
                                                       (const unsigned char*)data + 2);
        } else {
          node = librdf_new_node_from_uri_string(storage->world,
                                                 (const unsigned char*)data);
        }
      } else {
        if(!strncmp((char*)data, "nodeID://", 9)) {
          node = librdf_new_node_from_blank_identifier(storage->world,
                                                       (const unsigned char*)data + 9);
        } else {
          node = librdf_new_node_from_literal(storage->world,
                                              (const unsigned char *)data, NULL, 0);
        }
      }
      break;

    case VIRTUOSO_DV_RDF:
      if(1) {
	int failed = 0;
	char *s_type = rdf_type2string(storage, handle, l_type, &failed);
	char *s_lang = rdf_lang2string(storage, handle, l_lang, &failed);

	if(s_type)
	  u_type = librdf_new_uri(storage->world,(unsigned char *)s_type);

	/* Fail rather than return a literal that lacks one of them */
	if(!failed || !librdf_storage_virtuoso_connection_ended(storage, handle))
	  node = librdf_new_node_from_typed_literal(storage->world,
                                                    (const unsigned char *)data,
                                                    s_lang,
                                                    u_type);
	if(s_type)
	  LIBRDF_FREE(char*, s_type);
	if(s_lang)
	  LIBRDF_FREE(char*, s_lang);
	break;
      }

    case VIRTUOSO_DV_LONG_INT: /* integer */
      u_type = librdf_new_uri(storage->world,
                              (unsigned char *)"http://www.w3.org/2001/XMLSchema#integer");
      
      node = librdf_new_node_from_typed_literal(storage->world,
                                                (const unsigned char *)data,
                                                NULL, 
                                                u_type);
      break;

    case VIRTUOSO_DV_SINGLE_FLOAT: /* float */
      u_type = librdf_new_uri(storage->world,
                              (unsigned char *)"http://www.w3.org/2001/XMLSchema#float");
      
      node = librdf_new_node_from_typed_literal(storage->world,
                                                (const unsigned char *)data, NULL,
                                                u_type);
	break;

    case VIRTUOSO_DV_DOUBLE_FLOAT: /* double */
      u_type = librdf_new_uri(storage->world, 
                              (unsigned char *)"http://www.w3.org/2001/XMLSchema#double");
      
      node = librdf_new_node_from_typed_literal(storage->world,
                                                (const unsigned char *)data, 
                                                NULL,
                                                u_type);
      break;

    case VIRTUOSO_DV_NUMERIC: /* decimal */
      u_type = librdf_new_uri(storage->world,
                              (unsigned char *)"http://www.w3.org/2001/XMLSchema#decimal");
      
      node = librdf_new_node_from_typed_literal(storage->world,
                                                (const unsigned char *)data,
                                                NULL,
                                                u_type);
      break;

    case VIRTUOSO_DV_TIMESTAMP: /* datetime */
    case VIRTUOSO_DV_DATE:
    case VIRTUOSO_DV_TIME:
    case VIRTUOSO_DV_DATETIME:
      switch(dv_dt_type) {
        case VIRTUOSO_DT_TYPE_DATE:
          u_type = librdf_new_uri(storage->world,
                                  (unsigned char *)"http://www.w3.org/2001/XMLSchema#date");
          break;
        case VIRTUOSO_DT_TYPE_TIME:
          u_type = librdf_new_uri(storage->world,
                                  (unsigned char *)"http://www.w3.org/2001/XMLSchema#time");
          break;
        default:
          u_type = librdf_new_uri(storage->world,
                                  (unsigned char *)"http://www.w3.org/2001/XMLSchema#dateTime");
          break;
      }
      node = librdf_new_node_from_typed_literal(storage->world,
                                                (const unsigned char *)data,
                                                NULL,
                                                u_type);
      break;

    case VIRTUOSO_DV_TIMESTAMP_OBJ: /* ? what is this */
      break;

    case VIRTUOSO_DV_IRI_ID:
      node = librdf_new_node_from_literal(storage->world,
                                          (const unsigned char *)data,
                                          NULL,
                                          0);
      break;

    default:
      break; /* unexpected result type */
  }

  if(u_type)
    librdf_free_uri(u_type);

  if(!node)
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso result column %d with type %d could not be read",
               col, dvtype);

  return node;

  /* The drivers from Virtuoso 7.2.8 on reject every descriptor handle */
  no_type:
  librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
             "Virtuoso ODBC driver did not return the type of result column %d",
             col);
  return NULL;
}


/*
 * librdf_storage_virtuoso_check_iri:
 * @storage: the storage
 * @iri: string to use as an IRI
 *
 * INTERNAL - Check a string can be written inside <> in a SPARQL query
 *
 * SPARQL has no way to escape the characters that are not allowed in
 * an IRI: \u escapes are decoded before the query is parsed.
 *
 * Return value: non-0 if the string cannot be used
 **/
static int
librdf_storage_virtuoso_check_iri(librdf_storage *storage, const char *iri)
{
  const unsigned char *p;

  for(p = (const unsigned char*)iri; *p; p++) {
    if(*p <= 0x20 || strchr("<>\"{}|^`\\", *p)) {
      librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                 "Virtuoso query cannot use '%s' as a URI: character 0x%02X is not allowed",
                 iri, *p);
      return 1;
    }
  }

  return 0;
}


/*
 * librdf_storage_virtuoso_check_language:
 * @storage: the storage
 * @lang: literal language
 *
 * INTERNAL - Check a string can be written as a language in a SPARQL query
 *
 * Return value: non-0 if the string cannot be used
 **/
static int
librdf_storage_virtuoso_check_language(librdf_storage *storage,
                                       const char *lang)
{
  const char *p;

  for(p = lang; *p; p++) {
    if(!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
         (*p >= '0' && *p <= '9') || *p == '-')) {
      librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                 "Virtuoso query cannot use '%s' as a language", lang);
      return 1;
    }
  }

  return 0;
}


/*
 * librdf_storage_virtuoso_escape_literal:
 * @output: buffer of at least 2 * strlen(@value) + 1 bytes
 * @value: literal value
 *
 * INTERNAL - Escape a string to be written inside "" in a SPARQL query
 *
 * Return value: pointer to the NUL at the end of the output
 **/
static char*
librdf_storage_virtuoso_escape_literal(char *output, const char *value)
{
  for(; *value; value++) {
    char c = *value;

    if(c == '\n')
      c = 'n';
    else if(c == '\r')
      c = 'r';
    else if(c == '\t')
      c = 't';
    else if(c != '"' && c != '\\') {
      *output++ = c;
      continue;
    }
    *output++ = '\\';
    *output++ = c;
  }
  *output = '\0';

  return output;
}


/*
 * librdf_storage_virtuoso_node2string:
 * @storage: the storage
 * @node: node
 *
 * INTERNAL - Turn a node into a string that is safe to use in a SPARQL query
 *
 * Return value: new string or NULL on failure
 **/
static char*
librdf_storage_virtuoso_node2string(librdf_storage *storage, librdf_node *node)
{
  librdf_node_type type = librdf_node_get_type(node);
  size_t nodelen;
  char *ret = NULL;

  if(type == LIBRDF_NODE_TYPE_RESOURCE) {
    /* Get hash */
    char *uri = (char*)librdf_uri_as_counted_string(librdf_node_get_uri(node),
                                                    &nodelen);

    if(librdf_storage_virtuoso_check_iri(storage, uri))
      goto end;

    ret = LIBRDF_MALLOC(char*, nodelen + 3);
    if(!ret)
      goto end;

    strcpy(ret, "<");
    strcat(ret, uri);
    strcat(ret, ">");

  } else if(type == LIBRDF_NODE_TYPE_LITERAL) {
    /* Get hash */
    char *value, *datatype = 0;
    char *lang;
    librdf_uri *dt;
    size_t valuelen, langlen = 0, datatypelen = 0;

    value = (char *)librdf_node_get_literal_value_as_counted_string(node,
                                                                    &valuelen);
    lang = librdf_node_get_literal_value_language(node);
    if(lang)
      langlen = strlen(lang);
    dt = librdf_node_get_literal_value_datatype_uri(node);
    if(dt)
      datatype = (char *)librdf_uri_as_counted_string(dt, &datatypelen);
    if(datatype)
      datatypelen = strlen((const char*)datatype);

    if((lang && librdf_storage_virtuoso_check_language(storage, lang)) ||
       (datatype && librdf_storage_virtuoso_check_iri(storage, datatype)))
      goto end;

    /* Create literal string; escaping can double the length of the value */
    ret = LIBRDF_MALLOC(char*, valuelen * 2 + langlen + datatypelen + 8);
    if(!ret)
      goto end;

    strcpy(ret, "\"");
    librdf_storage_virtuoso_escape_literal(ret + 1, value);
    strcat(ret, "\"");
    if(lang && strlen(lang)) {
      strcat(ret, "@");
      strcat(ret, lang);
    }
    if(datatype) {
      strcat(ret, "^^<");
      strcat(ret,(const char*)datatype);
      strcat(ret, ">");
    }
  } else if(type == LIBRDF_NODE_TYPE_BLANK) {
    char *value = (char *)librdf_node_get_blank_identifier(node);

    if(librdf_storage_virtuoso_check_iri(storage, value))
      goto end;

    ret = LIBRDF_MALLOC(char*, strlen(value) + 5);
    if(!ret)
      goto end;

#if 1
    strcpy(ret, "<_:");
    strcat(ret, value);
    strcat(ret, ">");
#else
    strcpy(ret, "_:");
    strcat(ret, value);
#endif
  }

end:
  return ret;
}


/*
 * librdf_storage_virtuoso_icontext2string - Get the graph name for a context
 * @storage: the storage
 * @node: context node or NULL for the store's own graph
 *
 * The result belongs to @node or to @storage and must not be freed.
 *
 * Return value: shared string or NULL if @node is not a URI
 */
static const char *
librdf_storage_virtuoso_icontext2string(librdf_storage *storage,
                                        librdf_node *node)
{
  librdf_storage_virtuoso_instance* context;
  context = (librdf_storage_virtuoso_instance*)storage->instance;

  if(!node)
    return context->model_name;

  if(!librdf_node_is_resource(node)) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso storage can only use a URI as a context");
    return NULL;
  }

  return (const char*)librdf_uri_as_string(librdf_node_get_uri(node));
}


static char *
librdf_storage_virtuoso_context2string(librdf_storage *storage,
                                       librdf_node *node)
{
  librdf_storage_virtuoso_instance* context;
  char *ctxt_node = NULL;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  if(node) {
    ctxt_node = librdf_storage_virtuoso_node2string(storage, node);
  } else {
    if(librdf_storage_virtuoso_check_iri(storage, context->model_name))
      return NULL;

    ctxt_node = LIBRDF_MALLOC(char*, strlen(context->model_name) + 4);
    
    if(!ctxt_node)
      return NULL;

    sprintf(ctxt_node, "<%s>", context->model_name);
  }
  return ctxt_node;
}


static char *
librdf_storage_virtuoso_fcontext2string(librdf_storage *storage,
                                        librdf_node *node)
{
  char *ctxt_node = NULL;

  if(node) {
    ctxt_node = librdf_storage_virtuoso_node2string(storage, node);
  } else {
    ctxt_node = LIBRDF_MALLOC(char*, 5);
    if(!ctxt_node)
      return NULL;

    strcpy(ctxt_node, "<?g>");
  }
  return ctxt_node;
}


/*
 * librdf_storage_virtuoso_init_connections:
 * @storage: the storage
 *
 * INTERNAL - Initialize Virtuoso connection pool.
 *
 * Return value: Non-zero on success.
 **/
static int
librdf_storage_virtuoso_init_connections(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance* context;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_init_connections \n");
#endif
  /* Reset connection pool */
  context->connections = NULL;
  context->connections_count = 0;

  return 1;
}


/*
 * librdf_storage_virtuoso_connection_lost:
 * @connection: the connection
 *
 * INTERNAL - Check if the driver found that the server is gone
 *
 * It finds that only when it uses the connection.
 *
 * Return value: non-zero if so
 **/
static int
librdf_storage_virtuoso_connection_lost(librdf_storage_virtuoso_connection* connection)
{
#ifdef SQL_ATTR_CONNECTION_DEAD
  /* A driver may write a value as wide as SQLULEN, or only part of one */
  SQLULEN dead = 0;

  return connection->hdbc &&
         SQL_SUCCEEDED(SQLGetConnectAttr(connection->hdbc,
                                         SQL_ATTR_CONNECTION_DEAD, &dead,
                                         SQL_IS_UINTEGER, NULL)) && dead;
#else
  return 0;
#endif
}


/*
 * librdf_storage_virtuoso_close_connection:
 * @connection: the connection
 *
 * INTERNAL - Close a connection. Its slot is reusable after the last release.
 *
 * If the server is gone, this also closes the other connections that are not
 * in use.  Otherwise each of them would fail once after it is back.
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_close_connection(librdf_storage* storage,
                                         librdf_storage_virtuoso_connection* connection)
{
  SQLRETURN rc;
  librdf_storage_virtuoso_connection* statement;

  if(librdf_storage_virtuoso_connection_lost(connection)) {
    librdf_storage_virtuoso_instance* context;
    int i;

    /* Closing the others must not close this one again */
    if(VIRTUOSO_CONNECTION_OPEN == connection->status)
      connection->status = VIRTUOSO_CONNECTION_BUSY;

    context = (librdf_storage_virtuoso_instance*)storage->instance;
    for(i = 0; i < context->connections_count; i++) {
      if(VIRTUOSO_CONNECTION_OPEN == context->connections[i]->status)
        librdf_storage_virtuoso_close_connection(storage, context->connections[i]);
    }
  }

  /* The users of these find out from the broken flag of the connection */
  for(statement = connection->statements; statement; statement = statement->next) {
    if(statement->hstmt)
      SQLFreeHandle(SQL_HANDLE_STMT, statement->hstmt);
    statement->hstmt = NULL;
    statement->hdbc = NULL;
    statement->henv = NULL;
  }

  if(connection->hstmt) {
    rc = SQLFreeHandle(SQL_HANDLE_STMT, connection->hstmt);
    if(SQL_SUCCEEDED(rc))
      connection->hstmt = NULL;
  }

  if(connection->hdbc) {
    /* SQLDisconnect can leave a connection open with SQLSTATE 25000. */
    if(connection->broken)
      SQLEndTran(SQL_HANDLE_DBC, connection->hdbc, SQL_ROLLBACK);
    rc = SQLDisconnect(connection->hdbc);
    if(SQL_SUCCEEDED(rc))
      connection->hstmt = NULL;
    else if(connection->status != VIRTUOSO_CONNECTION_CLOSED)
      librdf_virtuoso_odbc_errors("SQLDisconnect()", storage->world, connection,
                                  SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    rc = SQLFreeHandle(SQL_HANDLE_DBC, connection->hdbc);
    if(!SQL_SUCCEEDED(rc)) {
      librdf_virtuoso_odbc_errors("SQLFreeHandle(hdbc)", storage->world,
                                  connection, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
      connection->broken = 1;
      connection->status = VIRTUOSO_CONNECTION_BUSY;
      return;
    }
    connection->hdbc = NULL;
  }

  if(connection->henv) {
    SQLFreeHandle(SQL_HANDLE_ENV, connection->henv);
    connection->henv = NULL;
  }

  if(connection->usage) {
    /* Its remaining users must not use their statements again */
    connection->broken = 1;
    return;
  }
  connection->transaction_aborted = 0;
  connection->broken = 0;
  connection->retired = 0;
  connection->quiet = 0;
  connection->statement_used = 0;
  connection->status = VIRTUOSO_CONNECTION_CLOSED;
}


/*
 * librdf_storage_virtuoso_finish_connections:
 * @storage: the storage
 *
 * INTERNAL - Finish all connections in Virtuoso connection pool and free structures.
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_finish_connections(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance* context;
  int i;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_finish_connections \n");
#endif
  /* Loop through connections and close */
  for(i = 0; i < context->connections_count; i++) {
    if(VIRTUOSO_CONNECTION_CLOSED != context->connections[i]->status) {
#ifdef LIBRDF_DEBUG_SQL
      LIBRDF_DEBUG2("virtuoso_close connection handle %p\n",
                    context->connections[i]->handle);
#endif
      librdf_storage_virtuoso_close_connection(storage, context->connections[i]);
    }
  }
  /* Closing one can also use the others */
  for(i = 0; i < context->connections_count; i++)
    LIBRDF_FREE(librdf_storage_virtuoso_connection*, context->connections[i]);
  /* Free structure and reset */
  if(context->connections_count) {
    LIBRDF_FREE(librdf_storage_virtuoso_connection**, context->connections);
    context->connections = NULL;
    context->connections_count = 0;
  }
}


/*
 * librdf_storage_virtuoso_get_transaction_handle:
 * @storage: the storage
 * @connection: the connection of the open transaction
 *
 * INTERNAL - get a handle that uses the connection of a transaction
 *
 * All the work of a transaction has to use its connection.  The first
 * user gets the connection itself.  A user that starts while that one is
 * still open, such as a change made while reading a stream, gets a handle
 * with its own statement so that neither disturbs the other's cursor.
 *
 * Return value: handle or NULL on failure
 **/
static librdf_storage_virtuoso_connection *
librdf_storage_virtuoso_get_transaction_handle(librdf_storage* storage,
                                               librdf_storage_virtuoso_connection* connection)
{
  librdf_storage_virtuoso_connection* handle;
  int rc;

  if(connection->broken)
    return NULL;

  if(connection->transaction_aborted) {
    /* The server aborted the transaction or a clear failed partway. */
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso transaction has to be rolled back");
    return NULL;
  }

  if(!connection->statement_used) {
    connection->statement_used = 1;
    connection->usage++;
    return connection;
  }

  handle = LIBRDF_CALLOC(librdf_storage_virtuoso_connection*, 1,
                         sizeof(*handle));
  if(!handle)
    return NULL;

  rc = SQLAllocHandle(SQL_HANDLE_STMT, connection->hdbc, &handle->hstmt);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLAllocHandle(hstmt)", storage->world,
                                connection, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    LIBRDF_FREE(librdf_storage_virtuoso_connection*, handle);
    return NULL;
  }

  handle->status = VIRTUOSO_CONNECTION_BUSY;
  handle->henv = connection->henv;
  handle->hdbc = connection->hdbc;
  handle->v_release_connection = connection->v_release_connection;
  handle->v_rdf2node = connection->v_rdf2node;
  handle->v_GetDataCHAR = connection->v_GetDataCHAR;
  handle->v_GetDataINT = connection->v_GetDataINT;
  handle->owner = connection;
  handle->next = connection->statements;
  connection->statements = handle;
  connection->usage++;

  return handle;
}


/*
 * librdf_storage_virtuoso_get_pool_handle:
 * @storage: the storage
 *
 * INTERNAL - get a connection that is not in use, even in a transaction
 *
 * This attempts to reuses any existing available pooled connection
 * otherwise creates a new connection to the server.
 *
 * Return value: handle or NULL on failure
 **/
static librdf_storage_virtuoso_connection *
librdf_storage_virtuoso_get_pool_handle(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance* context;
  librdf_storage_virtuoso_connection* connection= NULL;
  int i;
  int rc;
  short buflen;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_connection \n");
#endif
  /* Look for an open connection handle to return */
  for(i = 0; i < context->connections_count; i++) {
    if(context->connections[i]->broken && !context->connections[i]->usage)
      librdf_storage_virtuoso_close_connection(storage, context->connections[i]);
    if(VIRTUOSO_CONNECTION_OPEN == context->connections[i]->status) {
      context->connections[i]->status = VIRTUOSO_CONNECTION_BUSY;
      context->connections[i]->usage = 1;
      context->connections[i]->statement_used = 1;
      return context->connections[i];
    }
  }

  /* Look for a closed connection */
  for(i = 0; i < context->connections_count && !connection; i++) {
    if(VIRTUOSO_CONNECTION_CLOSED == context->connections[i]->status) {
      connection=context->connections[i];
      break;
    }
  }
  /* Expand connection pool if no closed connection was found */
  if(!connection) {
    /* Allocate new buffer with two extra slots */
    librdf_storage_virtuoso_connection** connections;
    connections = LIBRDF_CALLOC(librdf_storage_virtuoso_connection**,
                                LIBRDF_GOOD_CAST(size_t, context->connections_count + 2),
                                sizeof(librdf_storage_virtuoso_connection*));
    if(!connections)
      return NULL;

    connections[context->connections_count] =  LIBRDF_CALLOC(librdf_storage_virtuoso_connection*, 1, sizeof(librdf_storage_virtuoso_connection));
    if(!connections[context->connections_count]) {
      LIBRDF_FREE(librdf_storage_virtuoso_connection**, connections);
      return NULL;
    }

    connections[context->connections_count + 1] =  LIBRDF_CALLOC(librdf_storage_virtuoso_connection*, 1, sizeof(librdf_storage_virtuoso_connection));
    if(!connections[context->connections_count + 1]) {
      LIBRDF_FREE(librdf_storage_virtuoso_connection*, connections[context->connections_count]);
      LIBRDF_FREE(librdf_storage_virtuoso_connection**, connections);
      return NULL;
    }

    if(context->connections_count) {
      /* Copy old buffer to new */
      memcpy(connections, context->connections,
             sizeof(librdf_storage_virtuoso_connection*) * 
             LIBRDF_GOOD_CAST(size_t, context->connections_count));
      /* Free old buffer */
      LIBRDF_FREE(librdf_storage_virtuoso_connection**, context->connections);
    }

    /* Update buffer size and reset new connections */
    context->connections_count += 2;
    connection = connections[context->connections_count - 2];
    if(!connection) {
      LIBRDF_FREE(librdf_storage_virtuoso_connection**, connections);
      return NULL;
    }
    
    connection->status = VIRTUOSO_CONNECTION_CLOSED;
    connection->henv = NULL;
    connection->hdbc = NULL;
    connection->hstmt = NULL;

    connections[context->connections_count - 1]->status = VIRTUOSO_CONNECTION_CLOSED;
    connections[context->connections_count - 1]->henv = NULL;
    connections[context->connections_count - 1]->hdbc = NULL;
    connections[context->connections_count - 1]->hstmt = NULL;
    context->connections = connections;
  }

  /* Initialize closed Virtuoso connection handle */
  rc = SQLAllocHandle(SQL_HANDLE_ENV, NULL, &connection->henv);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso SQLAllocHandle(henv) failed");
    goto end;
  }

  SQLSetEnvAttr(connection->henv,
                SQL_ATTR_ODBC_VERSION,(SQLPOINTER) SQL_OV_ODBC3,
                SQL_IS_UINTEGER);

  rc = SQLAllocHandle(SQL_HANDLE_DBC, connection->henv, &connection->hdbc);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLAllocHandle(hdbc)", storage->world, connection,
                                SQL_HANDLE_ENV, LIBRDF_FROM_STORAGE);
    goto end;
  }

  rc = SQLDriverConnect(connection->hdbc, 0,(UCHAR *) context->conn_str,
                        SQL_NTS, context->outdsn,
                        LIBRDF_VIRTUOSO_CONTEXT_DSN_SIZE,
                        &buflen, SQL_DRIVER_COMPLETE);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLConnect()", storage->world, connection,
                                SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    goto end;
  }

  rc = SQLAllocHandle(SQL_HANDLE_STMT, connection->hdbc, &connection->hstmt);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLAllocHandle(hstmt)", storage->world, connection,
                                SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    goto end;
  }

  /* The server can have started again, even with another database such as a
   * backup.  The connection of an open transaction would be lost then. */
  if(!context->transaction_handle)
    librdf_storage_virtuoso_forget_literal_types(context);

  /* Update status and return */
  connection->v_release_connection = librdf_storage_virtuoso_release_handle;
  connection->v_rdf2node = rdf2node;
  connection->v_GetDataCHAR = vGetDataCHAR;
  connection->v_GetDataINT = vGetDataINT;
  connection->status = VIRTUOSO_CONNECTION_BUSY;
  connection->usage = 1;
  connection->statement_used = 1;
  return connection;

end:
  librdf_storage_virtuoso_close_connection(storage, connection);

  return NULL;
}


/*
 * librdf_storage_virtuoso_get_handle:
 * @storage: the storage
 *
 * INTERNAL - get a connection handle to the Virtuoso server
 *
 * Return value: handle or NULL on failure
 **/
librdf_storage_virtuoso_connection *
librdf_storage_virtuoso_get_handle(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance* context;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  if(context->transaction_handle)
    return librdf_storage_virtuoso_get_transaction_handle(storage,
                                                          context->transaction_handle);

  return librdf_storage_virtuoso_get_pool_handle(storage);
}


/*
 * librdf_storage_virtuoso_drop_connection_user:
 * @storage: the storage
 * @connection: a busy connection of the pool
 *
 * INTERNAL - End one use of a connection
 *
 * The connection of a transaction can have several users, such as a stream
 * that is freed after the transaction ends.  It returns to the pool when the
 * last one has gone.
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_drop_connection_user(librdf_storage* storage,
                                             librdf_storage_virtuoso_connection *connection)
{
  if(--connection->usage > 0)
    return;

  /* Closing a cursor finds out that the server is gone, but does not fail */
  if(connection->broken || connection->retired ||
     librdf_storage_virtuoso_connection_lost(connection))
    librdf_storage_virtuoso_close_connection(storage, connection);
  else
    connection->status = VIRTUOSO_CONNECTION_OPEN;
}


/*
 * librdf_storage_virtuoso_release_handle;
 * @storage: the storage
 * @handle: the Viruoso handle to release
 *
 * INTERNAL - Release a connection handle to Virtuoso server back to the pool
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_release_handle(librdf_storage* storage,
                                       librdf_storage_virtuoso_connection *handle)
{
  librdf_storage_virtuoso_instance* context;
  int i;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_release_handle %p \n", handle);
#endif
  if(handle->owner) {
    /* A statement of a transaction's connection */
    librdf_storage_virtuoso_connection *connection = handle->owner;
    librdf_storage_virtuoso_connection **link;

    for(link = &connection->statements; *link; link = &(*link)->next) {
      if(*link == handle) {
        *link = handle->next;
        break;
      }
    }
    if(handle->hstmt)
      SQLFreeHandle(SQL_HANDLE_STMT, handle->hstmt);
    LIBRDF_FREE(librdf_storage_virtuoso_connection*, handle);

    librdf_storage_virtuoso_drop_connection_user(storage, connection);
    return;
  }

  /* Look for busy connection handle to drop */
  for(i = 0; i < context->connections_count; i++) {
    if(VIRTUOSO_CONNECTION_BUSY == context->connections[i]->status &&
       context->connections[i] == handle) {
      handle->statement_used = 0;
      librdf_storage_virtuoso_drop_connection_user(storage, handle);
      return;
    }
  }

  librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
             "Unable to find busy connection(in pool of %i connections)",
             context->connections_count);
}


/*
 * librdf_storage_virtuoso_init:
 * @storage: the storage
 * @name: model name
 * @options:  dsn, user, password, host, database, [bulk].
 *
 * INTERNAL - Create connection to database.
 *
 * The boolean bulk option can be set to true if optimized inserts(table
 * locks and temporary key disabling) is wanted. Note that this will block
 * all other access, and requires table locking and alter table privileges.
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_init(librdf_storage* storage, const char *name,
                             librdf_hash* options)
{
  librdf_storage_virtuoso_instance* context;
  size_t len = 0;
  
  context = LIBRDF_CALLOC(librdf_storage_virtuoso_instance*, 
                          1, sizeof(*context));
  storage->instance = context;

  /* Must have connection parameters passed as options */
  if(!options)
    return 1;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_init \n");
#endif

  context->connections = NULL;
  context->connections_count = 0;
  context->storage = storage;
  context->password = librdf_hash_get_del(options, "password");
  context->user = librdf_hash_get_del(options, "user");
  context->dsn = librdf_hash_get_del(options, "dsn");
  context->host = librdf_hash_get_del(options, "host");
  context->database = librdf_hash_get_del(options, "database");
  context->charset = librdf_hash_get_del(options, "charset");

  if(!name)
    name="virt:DEFAULT";

  if(context->password)
    len += (strlen(context->password) + strlen("PWD=;"));
  if(context->user)
    len += (strlen(context->user) + strlen("UID=;"));
  if(context->dsn)
    len += (strlen(context->dsn) + strlen("DSN=;"));
  if(context->host)
    len += (strlen(context->host) + strlen("HOST=;"));
  if(context->database)
    len += (strlen(context->database) + strlen("DATABASE=;"));
  if(context->charset)
    len += (strlen(context->charset) + strlen("CHARSET=;"));

  context->conn_str = LIBRDF_MALLOC(char*, len + 16);
  if(!context->conn_str)
    return 1;

  context->model_name = LIBRDF_MALLOC(char*, strlen(name) + 1);
  if(!context->model_name)
    return 1;

  strcpy(context->model_name, name);

  /* Optimize loads? */
  context->bulk = (librdf_hash_get_as_boolean(options, "bulk") > 0);

  /* Truncate model? */
#if 0
/* ?? FIXME */
  if(!status && (librdf_hash_get_as_boolean(options, "new") > 0))
    status = librdf_storage_virtuoso_context_remove_statements(storage, NULL);
#endif

  if(!context->model_name || !context->dsn || !context->user ||
     !context->password)
    return 1;

  strcpy(context->conn_str, "");
  if(context->dsn) {
    strcat(context->conn_str, "DSN=");
    strcat(context->conn_str, context->dsn);
    strcat(context->conn_str, ";");
  }
  if(context->host) {
    strcat(context->conn_str, "HOST=");
    strcat(context->conn_str, context->host);
    strcat(context->conn_str, ";");
  }
  if(context->database) {
    strcat(context->conn_str, "DATABASE=");
    strcat(context->conn_str, context->database);
    strcat(context->conn_str, ";");
  }
  if(context->user) {
    strcat(context->conn_str, "UID=");
    strcat(context->conn_str, context->user);
    strcat(context->conn_str, ";");
  }
  if(context->password) {
    strcat(context->conn_str, "PWD=");
    strcat(context->conn_str, context->password);
    strcat(context->conn_str, ";");
  }
  if(context->charset) {
    strcat(context->conn_str, "CHARSET=");
    strcat(context->conn_str, context->charset);
    strcat(context->conn_str, ";");
  }

  /* Initialize Virtuoso connections */
  librdf_storage_virtuoso_init_connections(storage);

  return 0;
}


/*
 * librdf_storage_virtuoso_terminate:
 * @storage: the storage
 *
 * .
 *
 * Close the storage and database connections.
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_terminate(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance *context;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_terminate \n");
#endif
  /* This uses the connection so do it before closing them */
  if(context->transaction_handle)
    librdf_storage_virtuoso_transaction_rollback(storage);

  librdf_storage_virtuoso_finish_connections(storage);

  if(context->password)
    LIBRDF_FREE(char*, (char*)context->password);

  if(context->user)
    LIBRDF_FREE(char*, (char*)context->user);

  if(context->model_name)
    LIBRDF_FREE(char*, (char*)context->model_name);

  if(context->dsn)
    LIBRDF_FREE(char*, (char*)context->dsn);

  if(context->database)
    LIBRDF_FREE(char*, (char*)context->database);

  if(context->charset)
    LIBRDF_FREE(char*, (char*)context->charset);

  if(context->host)
    LIBRDF_FREE(char*, (char*)context->host);

  if(context->conn_str)
    LIBRDF_FREE(char*, (char*)context->conn_str);

  librdf_storage_virtuoso_forget_literal_types(context);
  librdf_storage_virtuoso_retry_literal_types(context);
}


/*
 * librdf_storage_virtuoso_open:
 * @storage: the storage
 * @model: the model
 *
 * .
 *
 * Create or open model in database(nop).
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_open(librdf_storage* storage, librdf_model* model)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_open \n");
#endif
  return 0;
}


/*
 * librdf_storage_virtuoso_close:
 * @storage: the storage
 *
 * .
 *
 * Close model(nop).
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_close(librdf_storage* storage)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_close \n");
#endif

  if(librdf_storage_virtuoso_transaction_get_handle(storage) &&
     librdf_storage_virtuoso_transaction_rollback(storage))
    return 1;

  return librdf_storage_virtuoso_sync(storage);
}


/*
 * librdf_storage_virtuoso_sync:
 * @storage: the storage
 *
 * Flush all tables, making sure they are saved on disk.
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_sync(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance *context;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_sync \n");
#endif

  /* Make sure optimizing for bulk operations is stopped? */
  if(context->bulk)
    librdf_storage_virtuoso_stop_bulk(storage);

  return 0;
}


/*
 * librdf_storage_virtuoso_size:
 * @storage: the storage
 *
 * .
 *
 * Close model(nop).
 *
 * Return value: Negative on failure.
 **/
static int
librdf_storage_virtuoso_size(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance *context;
  char model_size[]="select count(*) from(sparql define input:storage \"\" select * from named <%s> where { graph ?g {?s ?p ?o}})f";
  char *query;
  int count = -1;
  int rc;
  librdf_storage_virtuoso_connection *handle;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_size \n");
#endif

  if(librdf_storage_virtuoso_check_iri(storage, context->model_name))
    return -1;

  /* Get Virtuoso connection handle */
  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return -1;

  /* Query for number of statements */
  query = LIBRDF_MALLOC(char*, 
                        strlen(model_size) + strlen(context->model_name) + 2);
  if(!query) {
    librdf_storage_virtuoso_release_handle(storage, handle);
    return -1;
  }

  sprintf(query, model_size, context->model_name);

#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", query);
#endif

  rc = SQLExecDirect(handle->hstmt,(UCHAR *) query, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
    count = -1;
    goto end;
  }

  rc = SQLFetch(handle->hstmt);
  if(SQL_SUCCEEDED(rc)) {
    int is_null;
    if(vGetDataINT(storage->world, handle, 1, &is_null, &count) == -1)
      count = -1;
  } else if(rc != SQL_NO_DATA_FOUND) {
    rdf_virtuoso_ODBC_Errors("SQLFetch()", storage->world, handle);
  }
  SQLCloseCursor(handle->hstmt);

end:
  LIBRDF_FREE(char*, query);
  librdf_storage_virtuoso_release_handle(storage, handle);

  return count;
}


static int
librdf_storage_virtuoso_add_statement(librdf_storage* storage,
                                      librdf_statement* statement)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_add_statement \n");
#endif
  return librdf_storage_virtuoso_context_add_statement_helper(storage, NULL,
                                                              statement);
}


/*
 * librdf_storage_virtuoso_context_add_statement - Add a statement to a storage context
 * @storage: #librdf_storage object
 * @context_node: #librdf_node object
 * @statement: #librdf_statement statement to add
 *
 * Return value: non 0 on failure
 **/
static int
librdf_storage_virtuoso_context_add_statement(librdf_storage* storage,
                                              librdf_node* context_node,
                                              librdf_statement* statement)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_context_add_statements \n");
#endif
  return librdf_storage_virtuoso_context_add_statement_helper(storage,
                                                              context_node,
                                                              statement);
}


/*
 * librdf_storage_virtuoso_add_statements:
 * @storage: the storage
 * @statement_stream: the stream of statements
 *
 * .
 *
 * Add statements in stream to storage, without context.
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_add_statements(librdf_storage* storage,
                                       librdf_stream* statement_stream)
{
  int helper = 0;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_add_statements \n");
#endif

  while(!helper && !librdf_stream_end(statement_stream)) {
    librdf_statement* statement = librdf_stream_get_object(statement_stream);
    helper = librdf_storage_virtuoso_context_add_statement_helper(storage,
                                                                  NULL,
                                                                  statement);
    librdf_stream_next(statement_stream);
  }

  return helper;
}


/*
 * librdf_storage_virtuoso_context_add_statements:
 * @storage: the storage
 * @statement_stream: the stream of statements
 *
 * .
 *
 * Add statements in stream to storage, without context.
 *
 * Return value: Non-zero on failure.
 **/
static int
librdf_storage_virtuoso_context_add_statements(librdf_storage* storage,
                                               librdf_node* context_node,
                                               librdf_stream* statement_stream)
{
  librdf_storage_virtuoso_instance* context;
  int helper = 0;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_context_add_statements \n");
#endif

  /* Optimize for bulk loads? */
  if(context->bulk) {
    if(librdf_storage_virtuoso_start_bulk(storage))
      return 1;
  }

  while(!helper && !librdf_stream_end(statement_stream)) {
    librdf_statement* statement = librdf_stream_get_object(statement_stream);

    helper = librdf_storage_virtuoso_context_add_statement_helper(storage,
                                                                  context_node,
                                                                  statement);
    librdf_stream_next(statement_stream);
  }

  /* Optimize for bulk loads? */
  if(context->bulk) {
    if(librdf_storage_virtuoso_stop_bulk(storage))
      return 1;
  }

  return helper;
}


static int
BindCtxt(librdf_storage* storage, librdf_storage_virtuoso_connection *handle,
         SQLUSMALLINT col, const char *data, SQLLEN *ind)
{
  SQLUINTEGER ulen;
  int rc;

  *ind = SQL_NTS;
  ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(data));
  rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_CHAR,
                        SQL_VARCHAR, ulen, 0,(SQLPOINTER)data, 0, ind);
  if(!SQL_SUCCEEDED(rc))
    goto error;
  return 0;

error:
  rdf_virtuoso_ODBC_Errors("SQLBindParameter()", storage->world, handle);
  return -1;
}


static int
BindSP(librdf_storage* storage, librdf_storage_virtuoso_connection *handle,
       SQLUSMALLINT col, librdf_node *node, char **data, SQLLEN *ind)
{
  librdf_node_type type = librdf_node_get_type(node);
  SQLUINTEGER ulen;
  int rc;

  *ind = SQL_NTS;
  if(type == LIBRDF_NODE_TYPE_RESOURCE) {
    char *uri = (char *)librdf_uri_as_string(librdf_node_get_uri(node));
    ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(uri));

    rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_CHAR,
                          SQL_VARCHAR, ulen, 0, uri, 0, ind);
    if(!SQL_SUCCEEDED(rc))
      goto error;
  } else if(type == LIBRDF_NODE_TYPE_BLANK) {
    char *value = (char *)librdf_node_get_blank_identifier(node);
    char *bnode = NULL;

    bnode = LIBRDF_MALLOC(char*, strlen(value) + 5);
    if(!bnode)
      return -1;

    strcpy(bnode, "_:");
    strcat(bnode, value);
    *data = bnode;
    ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(bnode));

    rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_CHAR,
                          SQL_VARCHAR, ulen, 0, bnode, 0, ind);
    if(!SQL_SUCCEEDED(rc))
      goto error;

  } else {
    return -1;
  }
  return 0;

error:
  rdf_virtuoso_ODBC_Errors("SQLBindParameter()", storage->world, handle);
  return -1;
}


static int
BindObject(librdf_storage* storage, librdf_storage_virtuoso_connection *handle,
           SQLUSMALLINT col, librdf_node *node, char **data, long *iData,
           SQLLEN *ind1, SQLLEN *ind2, SQLLEN *ind3)
{
  librdf_node_type type = librdf_node_get_type(node);
  SQLUINTEGER ulen;
  int rc;

  if(type == LIBRDF_NODE_TYPE_RESOURCE) {
     char *uri = (char *)librdf_uri_as_string(librdf_node_get_uri(node));
     *iData = 1;
     *ind1 = 0;
     rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_SLONG,
                           SQL_INTEGER, 0, 0, iData, 0, ind1);
     if(!SQL_SUCCEEDED(rc))
       goto error;

     ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(uri));
     *ind2 = SQL_NTS;
     rc = SQLBindParameter(handle->hstmt, col+1, SQL_PARAM_INPUT, SQL_C_CHAR,
                           SQL_VARCHAR, ulen, 0, uri, 0, ind2);
     if(!SQL_SUCCEEDED(rc))
       goto error;
     *ind3 = SQL_NULL_DATA;
     rc = SQLBindParameter(handle->hstmt, col + 2, SQL_PARAM_INPUT, SQL_C_CHAR,
                           SQL_VARCHAR, ulen, 0, NULL, 0, ind3);
     if(!SQL_SUCCEEDED(rc))
       goto error;

  } else if(type == LIBRDF_NODE_TYPE_BLANK) {
     char *value = (char *)librdf_node_get_blank_identifier(node);
     char *bnode = NULL;

     bnode = LIBRDF_MALLOC(char*, strlen(value) + 5);
     if(!bnode)
       return -1;

     *data = bnode;
     strcpy(bnode, "_:");
     strcat(bnode, value);

     *iData = 1;
     *ind1 = 0;
     rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_SLONG,
                           SQL_INTEGER, 0, 0, iData, 0, ind1);
     if(!SQL_SUCCEEDED(rc))
       goto error;

     ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(bnode));
     *ind2 = SQL_NTS;
     rc = SQLBindParameter(handle->hstmt, col+1, SQL_PARAM_INPUT, SQL_C_CHAR,
                           SQL_VARCHAR, ulen, 0, bnode, 0, ind2);
     if(!SQL_SUCCEEDED(rc))
       goto error;
     *ind3 = SQL_NULL_DATA;
     rc = SQLBindParameter(handle->hstmt, col + 2, SQL_PARAM_INPUT, SQL_C_CHAR,
                           SQL_VARCHAR, ulen, 0, NULL, 0, ind3);
     if(!SQL_SUCCEEDED(rc))
       goto error;

  } else if(type == LIBRDF_NODE_TYPE_LITERAL) {
     char *value, *datatype = 0;
     char *lang;
     librdf_uri *dt;

     value = (char *)librdf_node_get_literal_value(node);
     lang = librdf_node_get_literal_value_language(node);
     dt = librdf_node_get_literal_value_datatype_uri(node);
     if(lang) {
       *iData = 5;
       *ind1 = 0;
       rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_SLONG,
                             SQL_INTEGER, 0, 0, iData, 0, ind1);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(value));
       *ind2 = SQL_NTS;
       rc = SQLBindParameter(handle->hstmt, col+1, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, ulen, 0, value, 0, ind2);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(lang));
       *ind3 = SQL_NTS;
       rc = SQLBindParameter(handle->hstmt, col + 2, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, ulen, 0, lang, 0, ind3);
       if(!SQL_SUCCEEDED(rc))
         goto error;

     } else if(dt) {
       *iData = 4;
       *ind1 = 0;
       rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_SLONG,
                             SQL_INTEGER, 0, 0, iData, 0, ind1);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(value));
       *ind2 = SQL_NTS;
       rc = SQLBindParameter(handle->hstmt, col+1, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, ulen, 0, value, 0, ind2);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       datatype = (char *)librdf_uri_as_string(dt);
       ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(datatype));
       *ind3 = SQL_NTS;
       rc = SQLBindParameter(handle->hstmt, col + 2, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, ulen, 0, datatype, 0, ind3);
       if(!SQL_SUCCEEDED(rc))
         goto error;

     } else {
       *iData = 3;
       *ind1 = 0;
       rc = SQLBindParameter(handle->hstmt, col, SQL_PARAM_INPUT, SQL_C_SLONG,
                             SQL_INTEGER, 0, 0, iData, 0, ind1);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       ulen = LIBRDF_BAD_CAST(SQLUINTEGER, strlen(value));
       *ind2 = SQL_NTS;
       rc = SQLBindParameter(handle->hstmt, col+1, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, ulen, 0, value, 0, ind2);
       if(!SQL_SUCCEEDED(rc))
         goto error;
       *ind3 = SQL_NULL_DATA;
       rc = SQLBindParameter(handle->hstmt, col + 2, SQL_PARAM_INPUT, SQL_C_CHAR,
                             SQL_VARCHAR, 0, 0, NULL, 0, ind3);
       if(!SQL_SUCCEEDED(rc))
         goto error;
     }
  } else {
    return -1;
  }
  return 0;

error:
  rdf_virtuoso_ODBC_Errors("SQLBindParameter()", storage->world, handle);
  return -1;
}


/*
 * librdf_storage_virtuoso_context_add_statement_helper - Perform actual addition of a statement to a storage context
 * @storage: #librdf_storage object
 * @statement: #librdf_statement statement to add
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_context_add_statement_helper(librdf_storage* storage,
                                                     librdf_node* context_node,
                                                     librdf_statement* statement)
{
  const char *insert_statement="sparql define output:format '_JAVA_' insert into graph iri(\?\?) { `iri(\?\?)` `iri(\?\?)` `bif:__rdf_long_from_batch_params(\?\?,\?\?,\?\?)` }";
  librdf_storage_virtuoso_connection *handle = NULL;
  int rc;
  int ret = 0;
  char *subject = NULL;
  char *predicate = NULL;
  char *object = NULL;
  const char *ctxt_node = NULL;
  librdf_node* nsubject = NULL;
  librdf_node* npredicate = NULL;
  librdf_node* nobject = NULL;
  SQLLEN ind, ind1, ind2;
  SQLLEN ind31, ind32, ind33;
  long iData;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_context_add_statement_helper \n");
#endif
  /* Get Virtuoso connection handle */
  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return 1;

  ctxt_node = librdf_storage_virtuoso_icontext2string(storage, context_node);

  nsubject = librdf_statement_get_subject(statement);
  npredicate = librdf_statement_get_predicate(statement);
  nobject = librdf_statement_get_object(statement);

  if(!nsubject || !npredicate || !nobject || !ctxt_node) {
    ret = 1;
    goto end;
  }

  if(librdf_storage_virtuoso_register_literal_type(storage, handle, nobject)) {
    ret = 1;
    goto end;
  }

  rc = BindCtxt(storage, handle, 1, ctxt_node, &ind);
  if(rc) {
    ret = 1;
    goto end;
  }

  rc = BindSP(storage, handle, 2, nsubject, &subject, &ind1);
  if(rc) {
    ret = 1;
    goto end;
  }
  rc = BindSP(storage, handle, 3, npredicate, &predicate, &ind2);
  if(rc) {
    ret = 1;
    goto end;
  }
  rc = BindObject(storage, handle, 4, nobject, &object, &iData, &ind31,
                  &ind32, &ind33);
  if(rc) {
    ret = 1;
    goto end;
  }

#ifdef VIRTUOSO_STORAGE_DEBUG
  printf("SQL: >>%s<<\n", insert_statement);
#endif
#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", insert_statement);
#endif
  rc = SQLExecDirect(handle->hstmt,(SQLCHAR *)insert_statement, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
    ret = -1;
    goto end;
  }

end:
  SQLFreeStmt(handle->hstmt, SQL_RESET_PARAMS);
  if(subject)
    LIBRDF_FREE(char*, subject);
  if(predicate)
    LIBRDF_FREE(char*, predicate);
  if(object)
    LIBRDF_FREE(char*, object);
  if(handle)
    librdf_storage_virtuoso_release_handle(storage, handle);

  return ret;
}


/*
 * librdf_storage_virtuoso_start_bulk - Prepare for bulk insert operation
 * @storage: the storage
 *
 * Return value: Non-zero on failure.
 */
static int
librdf_storage_virtuoso_start_bulk(librdf_storage* storage)
{
  return 1;
}


/*
 * librdf_storage_virtuoso_stop_bulk - End bulk insert operation
 * @storage: the storage
 *
 * Return value: Non-zero on failure.
 */
static int
librdf_storage_virtuoso_stop_bulk(librdf_storage* storage)
{
  return 1;
}


/*
 * librdf_storage_virtuoso_contains_statement:
 * @storage: the storage
 * @statement: a complete statement
 *
 * Test if a given complete statement is present in the model.
 *
 * Return value: Non-zero if the model contains the statement.
 **/
static int
librdf_storage_virtuoso_contains_statement(librdf_storage* storage,
                                           librdf_statement* statement)
{
  return librdf_storage_virtuoso_context_contains_statement(storage, NULL,
                                                            statement);
}


/*
 * librdf_storage_virtuoso_contains_statement:
 * @storage: the storage
 * @statement: a complete statement
 *
 * Test if a given complete statement is present in the model.
 *
 * Return value: Non-zero if the model contains the statement.
 **/
static int
librdf_storage_virtuoso_context_contains_statement(librdf_storage* storage,
                                                   librdf_node* context_node,
                                                   librdf_statement* statement)
{
  char find_statement[]="sparql define input:storage \"\" select * where {graph %s { %s %s %s }} limit 1";
  char *query = NULL;
  librdf_storage_virtuoso_connection *handle = NULL;
  int rc;
  int ret = 0;
  char *subject = NULL;
  char *predicate = NULL;
  char *object = NULL;
  char *ctxt_node = NULL;


#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_contains_statement \n");
#endif

  /* Get Virtuoso connection handle */
  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return 0;

  subject = librdf_storage_virtuoso_node2string(storage,
                                                librdf_statement_get_subject(statement));
  predicate = librdf_storage_virtuoso_node2string(storage,
                                                  librdf_statement_get_predicate(statement));
  object = librdf_storage_virtuoso_node2string(storage,
                                               librdf_statement_get_object(statement));
  if(!subject || !predicate || !object) {
    ret = 0;
    goto end;
  }

  ctxt_node = librdf_storage_virtuoso_context2string(storage, context_node);
  if(!ctxt_node) {
    ret = 0;
    goto end;
  }

  if(librdf_storage_virtuoso_register_literal_type(storage, handle,
                                                   librdf_statement_get_object(statement)))
    goto end;

  query = LIBRDF_MALLOC(char*, strlen(find_statement)+ strlen(ctxt_node)+ strlen(subject) + strlen(predicate) + strlen(object) + 1);
  if(!query) {
    ret = 0;
    goto end;
  }

  sprintf(query, find_statement, ctxt_node, subject, predicate, object);

#ifdef VIRTUOSO_STORAGE_DEBUG
  printf("SQL: >>%s<<\n", query);
#endif
#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", query);
#endif

  rc = SQLExecDirect(handle->hstmt,(SQLCHAR *)query, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
    ret = 0;
    goto end;
  }

  rc = SQLFetch(handle->hstmt);
  if(SQL_SUCCEEDED(rc)) {
    ret = 1;
  } else if(rc != SQL_NO_DATA_FOUND) {
    rdf_virtuoso_ODBC_Errors("SQLFetch()", storage->world, handle);
  }

  SQLCloseCursor(handle->hstmt);

end:
  if(query)
    LIBRDF_FREE(char*, query);
  if(ctxt_node)
    LIBRDF_FREE(char*, ctxt_node);
  if(subject)
    LIBRDF_FREE(char*, subject);
  if(predicate)
    LIBRDF_FREE(char*, predicate);
  if(object)
    LIBRDF_FREE(char*, object);
  if(handle)
    librdf_storage_virtuoso_release_handle(storage, handle);

  return ret;
}


/*
 * librdf_storage_virtuoso_name_execute:
 * @storage: the storage
 * @handle: connection handle
 * @statement: statement to execute
 * @name: name of a graph, datatype or language
 * @parameters: number of parameters in @statement, all of which are the name
 * @count: pointer to store the count that @statement returns, or NULL for a change
 *
 * INTERNAL - Execute a statement about one name
 *
 * Return value: 0 on success, > 0 if the statement was not executed
 * or < 0 on failure
 **/
static int
librdf_storage_virtuoso_name_execute(librdf_storage* storage,
                                     librdf_storage_virtuoso_connection *handle,
                                     const char *statement, const char *name,
                                     int parameters, unsigned long *count)
{
  SQLLEN ind = SQL_NTS;
  SQLSMALLINT columns;
  int ret = -1;
  int rc;
  int i;

  for(i = 1; i <= parameters; i++) {
    if(BindCtxt(storage, handle, i, name, &ind)) {
      ret = 1;
      goto end;
    }
  }

#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", statement);
#endif
  rc = SQLExecDirect(handle->hstmt, (SQLCHAR *)statement, SQL_NTS);
  if(rc == SQL_NO_DATA) {
    if(count)
      goto bad_count;
    ret = 0;
    goto end;
  }
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
    goto end;
  }

  rc = SQLNumResultCols(handle->hstmt, &columns);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLNumResultCols()", storage->world, handle);
    goto end;
  }
  if(count) {
    char buf[32];
    char *tail;
    SQLLEN len;

    if(columns != 1)
      goto bad_count;
    rc = SQLFetch(handle->hstmt);
    if(rc == SQL_NO_DATA)
      goto bad_count;
    if(!SQL_SUCCEEDED(rc)) {
      rdf_virtuoso_ODBC_Errors("SQLFetch()", storage->world, handle);
      goto end;
    }
    /* A graph can exceed SQL_C_LONG.  strtoul saturates on overflow,
     * which can trigger the no-progress fallback but cannot mean empty. */
    rc = SQLGetData(handle->hstmt, 1, SQL_C_CHAR, buf, sizeof(buf), &len);
    if(!SQL_SUCCEEDED(rc)) {
      rdf_virtuoso_ODBC_Errors("SQLGetData()", storage->world, handle);
      goto end;
    }
    if(len <= 0 || len >= (SQLLEN)sizeof(buf))
      goto bad_count;
    *count = strtoul(buf, &tail, 10);
    if(buf[0] < '0' || buf[0] > '9' || tail != buf + len)
      goto bad_count;
  }

  /* Consume any update report and check for deferred fetch errors,
   * including an incomplete aggregate due to a result timeout. */
  if(columns) {
    rc = SQLFetch(handle->hstmt);
    while(!count && SQL_SUCCEEDED(rc))
      rc = SQLFetch(handle->hstmt);
    if(SQL_SUCCEEDED(rc))
      goto bad_count;
    if(rc != SQL_NO_DATA) {
      rdf_virtuoso_ODBC_Errors("SQLFetch()", storage->world, handle);
      goto end;
    }
  }
  ret = 0;
  goto end;

bad_count:
  librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
             "Expected one non-negative Virtuoso count");

end:
  rc = SQLFreeStmt(handle->hstmt, SQL_CLOSE);
  if(!SQL_SUCCEEDED(rc)) {
    LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->broken = 1;
    rdf_virtuoso_ODBC_Errors("SQLFreeStmt(SQL_CLOSE)", storage->world, handle);
    ret = -1;
  }
  rc = SQLFreeStmt(handle->hstmt, SQL_RESET_PARAMS);
  if(!SQL_SUCCEEDED(rc)) {
    LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->broken = 1;
    rdf_virtuoso_ODBC_Errors("SQLFreeStmt(SQL_RESET_PARAMS)", storage->world, handle);
    ret = -1;
  }
  return ret;
}


/*
 * librdf_storage_virtuoso_get_version:
 * @storage: the storage
 * @handle: connection handle
 * @version: buffer for the version of the server, such as 07.20.3234
 * @length: size of @version
 *
 * INTERNAL - Get the version of the server, in a form that strcmp() can order
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_get_version(librdf_storage* storage,
                                    librdf_storage_virtuoso_connection *handle,
                                    char *version, SQLSMALLINT length)
{
  int rc;

  rc = SQLGetInfo(handle->hdbc, SQL_DBMS_VER, version, length, NULL);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors("SQLGetInfo(SQL_DBMS_VER)", storage->world,
                                handle, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    return 1;
  }
  return 0;
}


/*
 * Virtuoso gives each datatype and language a number, when any statement
 * first uses it, even a search.  It stores that in a table and also in
 * memory, which all clients share.  A rollback removes it only from the
 * table.  Then all literals that any client adds with it get a number
 * without a name, and so lose their datatype or language.
 *
 * So a new one is added in a statement that the server commits at once,
 * before the statement that needs it.  If a transaction is open, that takes
 * a second connection.  The name stays if the transaction is rolled back,
 * just as Virtuoso keeps a new URI.
 *
 * If the memory has a number that the table does not, put that one in the
 * table.  This also repairs the literals that already have it.  Never
 * remove it from the memory to get another.  The memory is the only place
 * where the server looks for the name when it writes N-Triples or Turtle,
 * and it can crash if the name is not there.  Another client can also be
 * about to commit it.  Locking does not prevent that: even at serializable
 * isolation, the server can fail to lock a row that does not exist while
 * other clients add rows near it.
 *
 * Do not use a SELECT from these tables here.  When several clients compile
 * one while the table grows, the optimizer of version 7 can free its
 * statistics twice and crash the server.  The functions of the server that
 * read the tables are compiled already, and it does not optimize an INSERT
 * of values.
 *
 * The memory has room for a limited number of names, in version 6 for only
 * 255 languages and 1000 datatypes.  So the table can have a name that the
 * memory does not.  The server then finds it when it stores a literal, but
 * does not put it back in the memory.
 *
 * Never put a number in the memory without checking that the table has this
 * name for it.  For a URI that the server does not accept, its functions use
 * the number for no datatype, and give that the name xsd:string.  After about
 * 32500 datatypes or languages, version 7 stores all new ones as the same
 * placeholder, without reporting it.  Nothing here can prevent that.
 *
 * Compare the names of datatypes with equ().  In version 7, a URI from
 * id_to_iri() and the same string from a table are not = each other.  Also,
 * id_to_iri() can return local: for the server's own host, but only in a
 * statement of a client.  The functions of the server have the host there.
 *
 * Version 7 has the fixed number 256 for geometries and does not allow it in
 * an RDF box without one.  It cannot be lost.
 *
 * If the table has another number than the memory, both stay as they are.
 * The server only changes the number in the memory after it has added the
 * row, so that needs someone to change the table.
 *
 * The server takes new numbers from a sequence.  It logs each new value of
 * that only in the transaction that used it.  So if one that is rolled back
 * is then committed here, log the sequence again.  Otherwise, the server
 * gives out the same number again after a crash, and that fails.  Never make
 * it more than 32512.  The server checks for just that value to find that
 * there are no more numbers, and version 7 can crash if it uses one.
 *
 * Do not use INSERT SOFT for these tables.  If several of them wait for a
 * row that is then rolled back, version 7 lets all of them succeed.  That
 * leaves one row with the name but the numbers of all in the other index.
 *
 * The transaction that a second connection waits for can be one that this
 * thread has to end, which the server cannot know.  So it only waits for a
 * limited time.  The statement that needs the name can still wait without a
 * limit for another client, as it can for a new URI.
 *
 * Do not use iri_to_id(?) in a SELECT to add the URI of a datatype.
 * Version 7 does remove a URI that was added that way if the transaction is
 * rolled back, and others can have used its ID.  What they stored with it
 * is then broken.  iri_to_id_nosignal(?) is safe, and so is
 * iri_to_id(?, 0), which adds nothing.
 *
 * To add a URI, the server waits for all other transactions that have added
 * one next to it in the index, such as another in the same namespace.  So
 * add the URI of the datatype on the connection that needs it, before
 * anything else.  The second connection would wait for that one.
 */
typedef enum {
  /* Check that the table has it with the number in the memory.  This fails
   * if not.  It stores both in the memory again, so that the server can also
   * find the name for the number there. */
  VIRTUOSO_LITERAL_TYPE_LOOKUP,
  /* Add it to the table and the memory, if neither has it */
  VIRTUOSO_LITERAL_TYPE_ADD,
  /* Put the number and name that the table has in the memory.  This fails if
   * the memory has a number that the table does not.  It does the same as
   * ADD first, so use the same connection. */
  VIRTUOSO_LITERAL_TYPE_LOAD,
  /* Add it to the table with the number in the memory, after waiting for
   * any transaction that is adding it.  This fails if there is no number,
   * or if the table has it by then. */
  VIRTUOSO_LITERAL_TYPE_KEEP,
  /* Log the sequence, so that no other can get the number in the memory */
  VIRTUOSO_LITERAL_TYPE_RESERVE
} librdf_storage_virtuoso_literal_type_action;

/* The URI of a datatype as the functions of the server store it */
#define VIRTUOSO_DATATYPE_NAME "uriqa_dynamic_local_replace(id_to_iri(iri_to_id(\?, 0)))"

/* The number of a datatype or language in the memory, or 0 */
#define VIRTUOSO_DATATYPE_CACHED "rdf_cache_id('t', " VIRTUOSO_DATATYPE_NAME ")"
#define VIRTUOSO_LANGUAGE_CACHED "rdf_cache_id('l', lower(\?))"

/* Its number from the memory, or else from the table, or else a new one */
#define VIRTUOSO_DATATYPE_NUMBER "DB.DBA.RDF_TWOBYTE_OF_DATATYPE(iri_to_id_nosignal(\?))"
#define VIRTUOSO_LANGUAGE_NUMBER "DB.DBA.RDF_TWOBYTE_OF_LANGUAGE(\?)"

/* Store a number, which is one of the above, in the memory if the table has
 * it with that name.  This fails otherwise, as the name is then NULL. */
#define VIRTUOSO_DATATYPE_STORE(number) \
  "select rdf_cache_id('t', case when " number " = 256 or " \
  "equ(cast(DB.DBA.RDF_DATATYPE_IRI_OF_LONG(rdf_box('', " \
  "either(equ(" number ", 256), 257, " number "), 257, 0, 1)) as varchar), " \
  "cast(" VIRTUOSO_DATATYPE_NAME " as varchar)) = 1 " \
  "then " VIRTUOSO_DATATYPE_NAME " end, " number ")"
#define VIRTUOSO_LANGUAGE_STORE(number) \
  "select rdf_cache_id('l', case when " \
  "DB.DBA.RDF_LANGUAGE_OF_LONG(rdf_box('', 257, " number ", 0, 1)) = " \
  "lower(\?) then lower(\?) end, " number ")"

/* Seconds that a second connection waits for other transactions.  The server
 * looks for statements that exceed this every two seconds. */
#define VIRTUOSO_LITERAL_TYPE_TIMEOUT 2

/* Seconds after a failure until the next try */
#define VIRTUOSO_LITERAL_TYPE_RETRY 60

/* Times to try if other clients add the same name, which can deadlock, or if
 * the memory drops it before it is in the table */
#define VIRTUOSO_LITERAL_TYPE_TRIES 5

/* An attribute of statements that only Virtuoso's driver has, SQL_TXN_TIMEOUT
 * in its virtext.h.  The server itself ends the statement and its locks.
 * With SQL_ATTR_QUERY_TIMEOUT the client stops waiting.  Its next call for
 * the statement asks the server to end that, and can then wait forever. */
#define VIRTUOSO_ATTR_TXN_TIMEOUT 5000


/*
 * librdf_storage_virtuoso_literal_type_execute:
 * @storage: the storage
 * @handle: connection handle
 * @action: what to do
 * @is_language: non-0 for a language, 0 for a datatype
 * @name: the language or the URI of the datatype
 *
 * INTERNAL - Read or change where Virtuoso has the number of a datatype or language
 *
 * There is another way to go on if LOOKUP, ADD or LOAD fails, so that is
 * logged only if a lookup finds that the transaction or the connection has
 * ended.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_literal_type_execute(librdf_storage* storage,
                                             librdf_storage_virtuoso_connection *handle,
                                             librdf_storage_virtuoso_literal_type_action action,
                                             int is_language, const char *name)
{
  static const struct {
    const char *statement;
    int parameters;
  } actions[2][5] = {
    {
      { VIRTUOSO_DATATYPE_STORE(VIRTUOSO_DATATYPE_CACHED), 6 },
      { "select " VIRTUOSO_DATATYPE_NUMBER, 1 },
      { VIRTUOSO_DATATYPE_STORE(VIRTUOSO_DATATYPE_NUMBER), 6 },
      { "insert into DB.DBA.RDF_DATATYPE (RDT_IID, RDT_TWOBYTE, RDT_QNAME) values (iri_to_id(\?, 0), nullif(" VIRTUOSO_DATATYPE_CACHED ", 0), " VIRTUOSO_DATATYPE_NAME ")", 3 },
      { "select sequence_set('RDF_DATATYPE_TWOBYTE', __min(" VIRTUOSO_DATATYPE_CACHED " + 1, 32512), 1)", 1 }
    }, {
      { VIRTUOSO_LANGUAGE_STORE(VIRTUOSO_LANGUAGE_CACHED), 4 },
      { "select " VIRTUOSO_LANGUAGE_NUMBER, 1 },
      { VIRTUOSO_LANGUAGE_STORE(VIRTUOSO_LANGUAGE_NUMBER), 4 },
      { "insert into DB.DBA.RDF_LANGUAGE (RL_ID, RL_TWOBYTE) values (lower(\?), nullif(" VIRTUOSO_LANGUAGE_CACHED ", 0))", 2 },
      { "select sequence_set('RDF_LANGUAGE_TWOBYTE', __min(" VIRTUOSO_LANGUAGE_CACHED " + 1, 32512), 1)", 1 }
    }
  };
  librdf_storage_virtuoso_connection *connection;
  int quiet;
  SQLULEN isolation = 0;
  int ret;

  connection = LIBRDF_VIRTUOSO_CONNECTION_OF(handle);
  quiet = connection->quiet;
  if(!quiet && action == VIRTUOSO_LITERAL_TYPE_LOOKUP)
    connection->quiet = 1;
  else if(action == VIRTUOSO_LITERAL_TYPE_ADD ||
          action == VIRTUOSO_LITERAL_TYPE_LOAD)
    connection->quiet = 2;

  if(action == VIRTUOSO_LITERAL_TYPE_LOOKUP ||
     action == VIRTUOSO_LITERAL_TYPE_LOAD)
    isolation = librdf_storage_virtuoso_relax_isolation(handle);

  ret = librdf_storage_virtuoso_name_execute(storage, handle,
                                             actions[is_language ? 1 : 0][action].statement,
                                             name,
                                             actions[is_language ? 1 : 0][action].parameters,
                                             NULL);

  librdf_storage_virtuoso_restore_isolation(storage->world, handle, isolation);
  connection->quiet = quiet;

  return ret;
}


/*
 * librdf_storage_virtuoso_connection_ended:
 * @storage: the storage
 * @handle: connection handle
 *
 * INTERNAL - Check if a connection or its open transaction has ended
 *
 * Return value: non-zero if so
 **/
static int
librdf_storage_virtuoso_connection_ended(librdf_storage* storage,
                                         librdf_storage_virtuoso_connection *handle)
{
  librdf_storage_virtuoso_instance* context;
  librdf_storage_virtuoso_connection *connection;

  context = (librdf_storage_virtuoso_instance*)storage->instance;
  connection = LIBRDF_VIRTUOSO_CONNECTION_OF(handle);

  return connection->broken ||
         (connection == context->transaction_handle &&
          connection->transaction_aborted);
}


/*
 * librdf_storage_virtuoso_get_literal_type_handle:
 * @storage: the storage
 *
 * INTERNAL - Get a second connection to commit a datatype or language with
 *
 * Return value: connection handle to release after use, or NULL on failure
 **/
static librdf_storage_virtuoso_connection*
librdf_storage_virtuoso_get_literal_type_handle(librdf_storage* storage)
{
  librdf_storage_virtuoso_connection *second;

  second = librdf_storage_virtuoso_get_pool_handle(storage);
  if(!second)
    return NULL;

  /* Close it afterwards, rather than change its settings back */
  second->retired = 1;

  if(!SQL_SUCCEEDED(SQLSetStmtAttr(second->hstmt, VIRTUOSO_ATTR_TXN_TIMEOUT,
                                   (SQLPOINTER)VIRTUOSO_LITERAL_TYPE_TIMEOUT,
                                   SQL_IS_UINTEGER))) {
    rdf_virtuoso_ODBC_Errors("SQLSetStmtAttr(SQL_TXN_TIMEOUT)", storage->world,
                             second);
    librdf_storage_virtuoso_release_handle(storage, second);
    return NULL;
  }

  /* There is another way to go on if it fails */
  second->quiet = 2;
  second->transaction_aborted = 0;

  return second;
}


/*
 * librdf_storage_virtuoso_keep_literal_type:
 * @storage: the storage
 * @second: handle from librdf_storage_virtuoso_get_literal_type_handle()
 * @is_language: non-0 for a language, 0 for a datatype
 * @name: the language or the URI of the datatype
 *
 * INTERNAL - Commit a datatype or language with the number in the memory
 *
 * Another client can change that number while this waits to add the row, but
 * not after that, as it first has to add the row itself.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_keep_literal_type(librdf_storage* storage,
                                          librdf_storage_virtuoso_connection *second,
                                          int is_language, const char *name)
{
  int failed;

  if(librdf_storage_virtuoso_set_autocommit(storage, second, SQL_AUTOCOMMIT_OFF)) {
    second->broken = 1;
    return 1;
  }

  failed = librdf_storage_virtuoso_literal_type_execute(storage, second,
                                                        VIRTUOSO_LITERAL_TYPE_KEEP,
                                                        is_language, name);
  if(!failed) {
    /* An administrator can forbid this, and it matters only after a crash */
    librdf_storage_virtuoso_literal_type_execute(storage, second,
                                                 VIRTUOSO_LITERAL_TYPE_RESERVE,
                                                 is_language, name);
    failed = librdf_storage_virtuoso_literal_type_execute(storage, second,
                                                          VIRTUOSO_LITERAL_TYPE_LOOKUP,
                                                          is_language, name);
  }

  if(!SQL_SUCCEEDED(SQLEndTran(SQL_HANDLE_DBC, second->hdbc,
                               failed ? SQL_ROLLBACK : SQL_COMMIT))) {
    second->broken = 1;
    return 1;
  }
  if(librdf_storage_virtuoso_set_autocommit(storage, second, SQL_AUTOCOMMIT_ON))
    second->broken = 1;

  return failed;
}


/*
 * librdf_storage_virtuoso_commit_literal_type:
 * @storage: the storage
 * @handle: handle of the connection that needs it
 * @is_language: non-0 for a language, 0 for a datatype
 * @name: the language or the URI of the datatype
 *
 * INTERNAL - Add and commit a datatype or language
 *
 * Without a transaction, the server commits it at once on @handle.  A second
 * connection is then used only to repair what a rollback left.
 *
 * If this had to wait for another transaction, or could not use a second
 * connection, no name is tried again for a while.  The next one would likely
 * have the same problem.
 *
 * Return value: 0 if the table has it now, <0 if it does not and that is
 * unlikely to change soon, >0 on other failures
 **/
static int
librdf_storage_virtuoso_commit_literal_type(librdf_storage* storage,
                                            librdf_storage_virtuoso_connection *handle,
                                            int is_language, const char *name)
{
  librdf_storage_virtuoso_instance* context;
  librdf_storage_virtuoso_connection *connection;
  librdf_storage_virtuoso_connection *second = NULL;
  time_t start;
  int tries;
  int found = 0;
  int conflict = 0;
  int blocked = 0;

  context = (librdf_storage_virtuoso_instance*)storage->instance;
  connection = LIBRDF_VIRTUOSO_CONNECTION_OF(handle);

  if(librdf_storage_virtuoso_connection_ended(storage, handle))
    return 1;

  if(context->transaction_handle) {
    if(!is_language &&
       librdf_storage_virtuoso_name_execute(storage, handle,
                                            "select iri_to_id_nosignal(\?)",
                                            name, 1, NULL))
      return 1;
    second = librdf_storage_virtuoso_get_literal_type_handle(storage);
    blocked = !second;
  } else
    connection->transaction_aborted = 0;

  start = time(NULL);
  for(tries = 0;
      tries < VIRTUOSO_LITERAL_TYPE_TRIES && !found && !blocked;
      tries++) {
    int failed;

    failed = librdf_storage_virtuoso_literal_type_execute(storage,
                                                          second ? second : handle,
                                                          VIRTUOSO_LITERAL_TYPE_ADD,
                                                          is_language, name);

    /* If that failed, another client can have added it */
    found = !librdf_storage_virtuoso_literal_type_execute(storage, handle,
                                                          VIRTUOSO_LITERAL_TYPE_LOOKUP,
                                                          is_language, name);
    if(librdf_storage_virtuoso_connection_ended(storage, handle))
      break;

    /* The table can have had it already, but not the memory */
    if(!found && !failed)
      found = !librdf_storage_virtuoso_literal_type_execute(storage,
                                                            second ? second : handle,
                                                            VIRTUOSO_LITERAL_TYPE_LOAD,
                                                            is_language, name);

    /* The memory had a number already, and the table does not have that */
    if(!found && !failed) {
      if(!second)
        second = librdf_storage_virtuoso_get_literal_type_handle(storage);
      /* If that fails, another client can have done the same first */
      if(second)
        found = !librdf_storage_virtuoso_keep_literal_type(storage, second,
                                                           is_language, name) ||
                !librdf_storage_virtuoso_literal_type_execute(storage, handle,
                                                              VIRTUOSO_LITERAL_TYPE_LOOKUP,
                                                              is_language, name);
      else
        blocked = 1;
    }

    /* The time alone does not show that this waited, as the network can be
     * slow */
    conflict = connection->transaction_aborted ||
               (second && second->transaction_aborted);
    if((conflict && time(NULL) - start >= VIRTUOSO_LITERAL_TYPE_TIMEOUT) ||
       (second && second->broken))
      blocked = 1;
  }

  if(second)
    librdf_storage_virtuoso_release_handle(storage, second);

  if(found)
    return 0;

  if(!librdf_storage_virtuoso_connection_ended(storage, handle)) {
    librdf_log(storage->world, 0, LIBRDF_LOG_WARN, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso could not commit the %s %s before its use, so literals can lose it%s",
               is_language ? "language" : "datatype", name,
               blocked ? ".  The same can happen to other new ones in the next minute." : "");
    if(blocked) {
      context->register_failed = time(NULL);
      context->register_blocked = 1;
    }
  }

  return (conflict || blocked) ? 1 : -1;
}


/*
 * librdf_storage_virtuoso_remember_literal_type:
 * @storage: the storage
 * @hash: pointer to one of the lists of datatypes and languages
 * @key: key
 * @value: value
 *
 * INTERNAL - Add a datatype or language to a list, creating it if needed
 *
 * If that fails, it is only looked up again.
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_remember_literal_type(librdf_storage* storage,
                                              librdf_hash** hash,
                                              librdf_hash_datum* key,
                                              librdf_hash_datum* value)
{
  if(!*hash) {
    *hash = librdf_new_hash(storage->world, NULL);
    if(*hash && librdf_hash_open(*hash, NULL, 0, 1, 1, NULL)) {
      librdf_free_hash(*hash);
      *hash = NULL;
    }
  }

  if(*hash)
    librdf_hash_put(*hash, key, value);
}


/*
 * librdf_storage_virtuoso_forget_literal_types:
 * @context: the storage instance
 *
 * INTERNAL - Forget which datatypes and languages the database has
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_forget_literal_types(librdf_storage_virtuoso_instance* context)
{
  if(context->h_lang) {
    librdf_free_hash(context->h_lang);
    context->h_lang = NULL;
  }
  if(context->h_type) {
    librdf_free_hash(context->h_type);
    context->h_type = NULL;
  }
  if(context->h_registered) {
    librdf_free_hash(context->h_registered);
    context->h_registered = NULL;
  }
}


/*
 * librdf_storage_virtuoso_retry_literal_types:
 * @context: the storage instance
 *
 * INTERNAL - Forget which datatypes and languages could not be committed
 *
 * Return value: None.
 **/
static void
librdf_storage_virtuoso_retry_literal_types(librdf_storage_virtuoso_instance* context)
{
  if(context->h_unregistered) {
    librdf_free_hash(context->h_unregistered);
    context->h_unregistered = NULL;
  }
  context->register_failed = 0;
  context->register_blocked = 0;
}


/*
 * librdf_storage_virtuoso_register_literal_type:
 * @storage: the storage
 * @handle: connection handle
 * @node: node that the next statement uses, or NULL
 *
 * INTERNAL - Make a new datatype or language of a literal safe to roll back
 *
 * This also corrects what an earlier rollback left, such as one of a query.
 *
 * It cannot always be committed first, such as when a query in the open
 * transaction locked the table by adding another, or when the user may only
 * read.  That is logged, but not a failure.  If the next statement stores the
 * node, the server uses the number that another transaction is adding, or adds
 * one in this transaction.  That is safe only if that transaction commits.
 * If not, a later use repairs it.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_register_literal_type(librdf_storage* storage,
                                              librdf_storage_virtuoso_connection *handle,
                                              librdf_node* node)
{
  librdf_storage_virtuoso_instance* context;
  librdf_hash_datum key, value;
  librdf_uri *datatype;
  const char *name;
  char version[32] = "";
  int is_language;

  if(!node || !librdf_node_is_literal(node))
    return 0;

  name = librdf_node_get_literal_value_language(node);
  is_language = (name != NULL);
  if(!name) {
    datatype = librdf_node_get_literal_value_datatype_uri(node);
    if(!datatype)
      return 0;
    name = (const char*)librdf_uri_as_string(datatype);
  }

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  /* A relative URI can be the same as a language */
  key.data = (void*)name;
  key.size = strlen(name);
  value.data = (void*)(is_language ? "l" : "t");
  value.size = 1;
  if(context->h_registered &&
     librdf_hash_exists(context->h_registered, &key, &value) > 0)
    return 0;

  /* Virtuoso 5 does not have rdf_cache_id(), and 6.0 does not have
   * uriqa_dynamic_local_replace() */
  if(librdf_storage_virtuoso_get_version(storage, handle, version, sizeof(version)))
    return 1;
  if(strcmp(version, "06.01") < 0)
    return 0;

  if(librdf_storage_virtuoso_literal_type_execute(storage, handle,
                                                  VIRTUOSO_LITERAL_TYPE_LOOKUP,
                                                  is_language, name)) {
    time_t now = time(NULL);
    int rc = 1;

    if(context->register_failed &&
       (now < context->register_failed ||
        now - context->register_failed >= VIRTUOSO_LITERAL_TYPE_RETRY))
      librdf_storage_virtuoso_retry_literal_types(context);

    /* Do not wait or fail again for each literal */
    if(!context->register_blocked &&
       (!context->h_unregistered ||
        librdf_hash_exists(context->h_unregistered, &key, &value) <= 0))
      rc = librdf_storage_virtuoso_commit_literal_type(storage, handle,
                                                       is_language, name);

    if(librdf_storage_virtuoso_connection_ended(storage, handle))
      return 1;

    if(rc < 0) {
      librdf_storage_virtuoso_remember_literal_type(storage,
                                                    &context->h_unregistered,
                                                    &key, &value);
      if(!context->register_failed)
        context->register_failed = now;
    }
    if(rc)
      return 0;
  }

  librdf_storage_virtuoso_remember_literal_type(storage, &context->h_registered,
                                                &key, &value);

  return 0;
}


/*
 * librdf_storage_virtuoso_clear_graph:
 * @storage: the storage
 * @handle: connection handle
 * @graph: graph name
 *
 * INTERNAL - Remove all the triples of a graph
 *
 * CLEAR GRAPH searches for the triples with exclusive locks.  Those
 * conflict with other transactions' uncommitted triples near them in the
 * indexes, including ones in other graphs, so transactions that clear and
 * fill different graphs deadlock or stop each other.  In Virtuoso 6 it
 * also commits the transaction.  In a transaction, search with shared
 * locks instead.  At the default isolation level that does not wait, and
 * each triple is still locked as it is removed.
 *
 * Do not add anything to the graph here to lock it, even if the same
 * transaction removes it.  When Virtuoso 7 recovers from a crash it can
 * apply the changes of one transaction in another order, and then what was
 * added stays.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_clear_graph(librdf_storage* storage,
                                    librdf_storage_virtuoso_connection *handle,
                                    const char *graph)
{
  const char *clear_statement="sparql clear graph iri(\?\?)";
  const char *delete_statement="sparql define input:storage \"\" define sql:table-option \"__lock\" delete from graph iri(\?\?) { \?s \?p \?o } where { graph `iri(\?\?)` { \?s \?p \?o } }";
  const char *old_delete_statement="sparql define input:storage \"\" delete from graph iri(\?\?) { \?s \?p \?o } where { graph `iri(\?\?)` { \?s \?p \?o } }";
  /* Unlike SPARQL, this counts triples that the user is not allowed to read */
  const char *count_statement="select count(*) from DB.DBA.RDF_QUAD where G = iri_to_id(\?, 0)";
  librdf_storage_virtuoso_instance* context;
  char version[32] = "";
  unsigned long total;
  unsigned long before;
  unsigned long left;
  int ret;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  if(!context->transaction_handle)
    return librdf_storage_virtuoso_name_execute(storage, handle,
                                                clear_statement, graph, 1, NULL);

  if(librdf_storage_virtuoso_get_version(storage, handle, version, sizeof(version)))
    return -1;
  /* Virtuoso 7.1, the first with this lock option, reports 07.10.xxxx */
  if(strcmp(version, "07.10") < 0)
    delete_statement = old_delete_statement;

  ret = librdf_storage_virtuoso_name_execute(storage, handle, count_statement,
                                             graph, 1, &total);
  if(ret)
    return ret;

  if(!total) {
    /* The older statement could wait for changes to other graphs */
    if(delete_statement == old_delete_statement)
      return 0;
    /* Nothing is removed, but this fails if the user has no right to */
    return librdf_storage_virtuoso_name_execute(storage, handle,
                                                delete_statement, graph, 2, NULL);
  }

  /* A server can limit how many triples one statement removes, without
   * reporting it, so repeat until the graph is empty. */
  for(left = total; left > 0; ) {
    before = left;
    ret = librdf_storage_virtuoso_name_execute(storage, handle,
                                               delete_statement, graph, 2, NULL);
    if(ret) {
      /* When it is refused, the transaction is still as it was */
      if(!LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->transaction_aborted &&
         !LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->broken &&
         !librdf_storage_virtuoso_name_execute(storage, handle, count_statement,
                                               graph, 1, &left) &&
         left == total)
        return ret;
      break;
    }

    ret = librdf_storage_virtuoso_name_execute(storage, handle, count_statement,
                                               graph, 1, &left);
    if(ret)
      break;

    if(left >= before) {
      /* The search cannot find the triples, such as for a user who can write
       * to the graph but not read it. */
      if(strcmp(version, "07.00") < 0) {
        librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                   "Virtuoso cannot clear graph %s in a transaction", graph);
        ret = -1;
      } else
        ret = librdf_storage_virtuoso_name_execute(storage, handle,
                                                   clear_statement, graph, 1, NULL);
      break;
    }
  }

  /* Do not let a commit save part of this */
  if(ret)
    LIBRDF_VIRTUOSO_CONNECTION_OF(handle)->transaction_aborted = 1;

  return ret;
}


/*
 * librdf_storage_virtuoso_remove_statement:
 * @storage: #librdf_storage object
 * @statement: #librdf_statement statement to remove
 *
 * Remove a statement from storage.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_remove_statement(librdf_storage* storage, librdf_statement* statement)
{
  return librdf_storage_virtuoso_context_remove_statement(storage, NULL,
                                                          statement);
}


/*
 * librdf_storage_virtuoso_context_remove_statement - Remove a statement from a storage context
 * @storage: #librdf_storage object
 * @context_node: #librdf_node object
 * @statement: #librdf_statement statement to remove
 *
 * Remove a statement from storage.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_context_remove_statement(librdf_storage* storage,
                                                 librdf_node* context_node,
                                                 librdf_statement* statement)
{
  const char *sdelete="sparql define output:format '_JAVA_' delete from graph iri(\?\?) {`iri(\?\?)` `iri(\?\?)` `bif:__rdf_long_from_batch_params(\?\?,\?\?,\?\?)`}";
  const char *sdelete_match="sparql delete from graph <%s> { %s %s %s } from <%s> where { %s %s %s }";
  char *query = NULL;
  librdf_storage_virtuoso_connection *handle = NULL;
  int rc;
  int ret = 0;
  char *subject = NULL;
  char *predicate = NULL;
  char *object = NULL;
  const char *ctxt_node = NULL;
  librdf_node* nsubject = NULL;
  librdf_node* npredicate = NULL;
  librdf_node* nobject = NULL;
  SQLLEN ind, ind1, ind2;
  SQLLEN ind31, ind32, ind33;
  long iData;


#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_context_remove_statement \n");
#endif

  /* Get Virtuoso connection handle */
  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return 1;

  ctxt_node = librdf_storage_virtuoso_icontext2string(storage, context_node);
  if(!ctxt_node) {
    ret = 1;
    goto end;
  }

  nsubject = librdf_statement_get_subject(statement);
  npredicate = librdf_statement_get_predicate(statement);
  nobject = librdf_statement_get_object(statement);

  if(nsubject == NULL && npredicate == NULL && nobject == NULL && ctxt_node != NULL) {
    ret = librdf_storage_virtuoso_clear_graph(storage, handle, ctxt_node);
    goto release;
  } else if(nsubject != NULL && npredicate != NULL && nobject != NULL &&
            ctxt_node != NULL) {
    if(librdf_storage_virtuoso_register_literal_type(storage, handle, nobject)) {
      ret = 1;
      goto end;
    }
    ind = SQL_NTS;
    rc = BindCtxt(storage, handle, 1, ctxt_node, &ind);
    if(rc) {
      ret = 1;
      goto end;
    }
    ind1 = SQL_NTS;
    rc = BindSP(storage, handle, 2, nsubject, &subject, &ind1);
    if(rc) {
      ret = 1;
      goto end;
    }
    ind2 = SQL_NTS;
    rc = BindSP(storage, handle, 3, npredicate, &predicate, &ind2);
    if(rc) {
      ret = 1;
      goto end;
    }
    rc = BindObject(storage, handle, 4, nobject, &object, &iData, &ind31,
                    &ind32, &ind33);
    if(rc) {
      ret = 1;
      goto end;
    }
#ifdef VIRTUOSO_STORAGE_DEBUG
    printf("SQL: >>%s<<\n", sdelete);
#endif
    rc = SQLExecDirect(handle->hstmt,(SQLCHAR *)sdelete, SQL_NTS);
    if(!SQL_SUCCEEDED(rc)) {
      rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
      ret = -1;
      goto end;
    }
  } else {

    subject = librdf_storage_virtuoso_node2string(storage, nsubject);
    predicate = librdf_storage_virtuoso_node2string(storage, npredicate);
    object = librdf_storage_virtuoso_node2string(storage, nobject);

    if(subject && predicate && object)
      query = LIBRDF_MALLOC(char*, strlen(sdelete_match) +
                            strlen(ctxt_node)*2 + strlen(subject)*2 +
                            strlen(predicate)*2 + strlen(object)*2 +1);

    if(!query) {
      ret = 1;
      goto end;
    }
    if(librdf_storage_virtuoso_register_literal_type(storage, handle, nobject)) {
      ret = 1;
      goto end;
    }

    sprintf(query, sdelete_match, ctxt_node, subject, predicate, object,
            ctxt_node, subject, predicate, object);

#ifdef VIRTUOSO_STORAGE_DEBUG
    printf("SQL: >>%s<<\n", query);
#endif
#ifdef LIBRDF_DEBUG_SQL
    LIBRDF_DEBUG2("SQL: >>%s<<\n", query);
#endif
    rc = SQLExecDirect(handle->hstmt,(SQLCHAR *)query, SQL_NTS);
    if(!SQL_SUCCEEDED(rc)) {
      rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, handle);
      ret = -1;
      goto end;
    }
  }

end:
  SQLFreeStmt(handle->hstmt, SQL_RESET_PARAMS);
  if(query)
    LIBRDF_FREE(char*, query);
  if(subject)
    LIBRDF_FREE(char*, subject);
  if(predicate)
    LIBRDF_FREE(char*, predicate);
  if(object)
    LIBRDF_FREE(char*, object);
release:
  if(handle) {
    librdf_storage_virtuoso_release_handle(storage, handle);
  }

  return ret;
}


/*
 * librdf_storage_virtuoso_context_remove_statements - Remove all statement from a storage context
 * @storage: #librdf_storage object
 * @context_node: #librdf_node object
 *
 * Remove statements from storage.
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_context_remove_statements(librdf_storage* storage,
                                                  librdf_node* context_node)
{
  librdf_storage_virtuoso_connection *handle = NULL;
  int ret = 1;
  const char *ctxt_node;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_context_remove_statements \n");
#endif

  /* Get Virtuoso connection handle */
  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return 1;

  ctxt_node = librdf_storage_virtuoso_icontext2string(storage, context_node);
  if(ctxt_node)
    ret = librdf_storage_virtuoso_clear_graph(storage, handle, ctxt_node);

  librdf_storage_virtuoso_release_handle(storage, handle);

  return ret;
}


/*
 * librdf_storage_virtuoso_serialise - Return a stream of all statements in a storage
 * @storage: the storage
 *
 * Return a stream of all statements in a storage.
 *
 * Return value: a #librdf_stream or NULL on failure
 **/
static librdf_stream*
librdf_storage_virtuoso_serialise(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance* context;
  librdf_node *node;
  librdf_stream *stream;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  node = librdf_new_node_from_uri_string(storage->world,(const unsigned char*)context->model_name);

  stream = librdf_storage_virtuoso_find_statements_in_context(storage, NULL,
                                                              node);
  librdf_free_node(node);

  return stream;
}


/*
 * librdf_storage_virtuoso_context_serialise - List all statements in a storage context
 * @storage: #librdf_storage object
 * @context_node: #librdf_node object
 *
 * Return a stream of all statements in a storage.
 *
 * Return value: #librdf_stream of statements or NULL on failure or context is empty
 **/
static librdf_stream*
librdf_storage_virtuoso_context_serialise(librdf_storage* storage, librdf_node* context_node)
{
  return librdf_storage_virtuoso_find_statements_in_context(storage, NULL,
                                                            context_node);
}


static int librdf_storage_virtuoso_find_statements_in_context_end_of_stream(void* context);
static int librdf_storage_virtuoso_find_statements_in_context_next_statement(void* context);
static void* librdf_storage_virtuoso_find_statements_in_context_get_statement(void* context, int flags);
static void librdf_storage_virtuoso_find_statements_in_context_finished(void* context);

/*
 * librdf_storage_virtuoso_find_statements - Find a graph of statements in storage.
 * @storage: the storage
 * @statement: the statement to match
 *
 * Return a stream of statements matching the given statement(or
 * all statements if NULL).  Parts(subject, predicate, object) of the
 * statement can be empty in which case any statement part will match that.
 *
 * Return value: a #librdf_stream or NULL on failure
 **/
static librdf_stream*
librdf_storage_virtuoso_find_statements(librdf_storage* storage,
                                        librdf_statement* statement)
{
  librdf_storage_virtuoso_instance* context;
  librdf_node *node;
  librdf_stream *stream;

  context = (librdf_storage_virtuoso_instance*)storage->instance;

  node = librdf_new_node_from_uri_string(storage->world,(const unsigned char*)context->model_name);

  stream = librdf_storage_virtuoso_find_statements_in_context(storage,
                                                              statement, node);
  librdf_free_node(node);

  return stream;
}


/*
 * librdf_storage_virtuoso_find_statements_in_context - Find a graph of statements in a storage context.
 * @storage: the storage
 * @statement: the statement to match
 * @context_node: the context to search
 *
 * Return a stream of statements matching the given statement(or
 * all statements if NULL).  Parts(subject, predicate, object) of the
 * statement can be empty in which case any statement part will match that.
 *
 * Return value: a #librdf_stream or NULL on failure
 **/
static librdf_stream*
librdf_storage_virtuoso_find_statements_in_context(librdf_storage* storage,
                                                   librdf_statement* statement,
                                                   librdf_node* context_node)
{
  char find_statement[]="sparql select * from %s where { %s %s %s }";
  char *query = NULL;
  librdf_storage_virtuoso_sos_context *sos = NULL;
  int rc = 0;
  librdf_node *subject = NULL, *predicate = NULL, *object = NULL;
  const char *s_subject = NULL;
  const char *s_predicate = NULL;
  const char *s_object = NULL;
  const char *ctxt_node = NULL;

  librdf_stream *stream = NULL;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_find_statements_in_context \n");
#endif
  /* Initialize sos context */
  sos = LIBRDF_CALLOC(librdf_storage_virtuoso_sos_context*, 1, sizeof(*sos));
  if(!sos)
    return NULL;

  sos->storage = storage;
  librdf_storage_add_reference(sos->storage);

  if(statement)
    sos->query_statement = librdf_new_statement_from_statement(statement);
  if(context_node)
    sos->query_context = librdf_new_node_from_node(context_node);

  sos->current_statement = NULL;
  sos->current_context = NULL;

  /* Get Vrtuoso connection handle */
  sos->handle = librdf_storage_virtuoso_get_handle(storage);
  if(!sos->handle) {
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

  if(statement) {
    subject = librdf_statement_get_subject(statement);
    predicate = librdf_statement_get_predicate(statement);
    object = librdf_statement_get_object(statement);
  }

  if(subject) {
    s_subject = librdf_storage_virtuoso_node2string(storage, subject);
    if(!s_subject) {
      librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
      goto end;
    }
    if(strlen(s_subject) == 0) {
      subject = NULL;
      LIBRDF_FREE(char*, (char*)s_subject);
    }
  }
  if(predicate) {
    s_predicate = librdf_storage_virtuoso_node2string(storage, predicate);
    if(!s_predicate) {
      librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
      goto end;
    }
    if(strlen(s_predicate) == 0) {
      predicate = NULL;
      LIBRDF_FREE(char*, (char*)s_predicate);
    }
  }
  if(object) {
    s_object = librdf_storage_virtuoso_node2string(storage, object);
    if(!s_object) {
      librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
      goto end;
    }
    if(strlen(s_object) == 0) {
      object = NULL;
      LIBRDF_FREE(char*, (char*)s_object);
    }
  }

  if(librdf_storage_virtuoso_register_literal_type(storage, sos->handle, object)) {
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

  if(!subject)
    s_subject="?s";

  if(!predicate)
    s_predicate="?p";

  if(!object)
    s_object="?o";

  ctxt_node = librdf_storage_virtuoso_fcontext2string(storage, context_node);
  if(!ctxt_node) {
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

  query = LIBRDF_MALLOC(char*, strlen(find_statement) + 
                               strlen(ctxt_node) + strlen(s_subject) +
                               strlen(s_predicate) + strlen(s_object)+1);
  if(!query) {
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

  sprintf(query, find_statement, ctxt_node, s_subject, s_predicate, s_object);

#ifdef VIRTUOSO_STORAGE_DEBUG
  printf("SQL: >>%s<<\n", query);
#endif
#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", query);
#endif

  rc = SQLExecDirect(sos->handle->hstmt,(SQLCHAR *)query, SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, sos->handle);
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

  sos->cursor_open = 1;

  /* Get first statement, if any, and initialize stream.  This only fails
   * on an error; having no results is not a failure.
   */
  if(librdf_storage_virtuoso_find_statements_in_context_next_statement(sos) ) {
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);
    goto end;
  }

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_find_statements \n");
#endif
  stream = librdf_new_stream(storage->world,(void*)sos,
                           &librdf_storage_virtuoso_find_statements_in_context_end_of_stream,
                           &librdf_storage_virtuoso_find_statements_in_context_next_statement,
                           &librdf_storage_virtuoso_find_statements_in_context_get_statement,
                           &librdf_storage_virtuoso_find_statements_in_context_finished);

  if(!stream)
    librdf_storage_virtuoso_find_statements_in_context_finished((void*)sos);

end:
  if(query)
    LIBRDF_FREE(char*, (char*)query);
  if(ctxt_node)
    LIBRDF_FREE(char*, (char*)ctxt_node);
  if(subject && s_subject)
    LIBRDF_FREE(char*, (char*)s_subject);
  if(predicate && s_predicate)
    LIBRDF_FREE(char*, (char*)s_predicate);
  if(object && s_object)
    LIBRDF_FREE(char*, (char*)s_object);

  return stream;
}


/*
 * librdf_storage_virtuoso_find_statements_with_options - Find a graph of statements in a storage context with options.
 * @storage: the storage
 * @statement: the statement to match
 * @context_node: the context to search
 * @options: #librdf_hash of match options or NULL
 *
 * Return a stream of statements matching the given statement(or
 * all statements if NULL).  Parts(subject, predicate, object) of the
 * statement can be empty in which case any statement part will match that.
 *
 * Return value: a #librdf_stream or NULL on failure
 **/
static librdf_stream*
librdf_storage_virtuoso_find_statements_with_options(librdf_storage* storage,
                                                     librdf_statement* statement,
                                                     librdf_node* context_node,
                                                     librdf_hash* options)
{
  return librdf_storage_virtuoso_find_statements_in_context(storage, statement,
                                                            context_node);
}


static int
librdf_storage_virtuoso_find_statements_in_context_end_of_stream(void* context)
{
  librdf_storage_virtuoso_sos_context* sos = (librdf_storage_virtuoso_sos_context*)context;

  return (sos->current_statement == NULL);
}


/*
 * librdf_storage_virtuoso_find_statements_in_context_fetch_statement:
 * @sos: stream context
 *
 * INTERNAL - Read the next statement, or set the current one to NULL at the end
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_find_statements_in_context_fetch_statement(librdf_storage_virtuoso_sos_context* sos)
{
  librdf_node *subject = NULL, *predicate = NULL, *object = NULL;
  librdf_node *node;
  SQLUSMALLINT colNum;
  short numCols;
  int rc;

#ifdef VIRTUOSO_STORAGE_DEBUG
  printf("librdf_storage_virtuoso_find_statements_in_context_fetch_statement\n");
#endif

  if(LIBRDF_VIRTUOSO_CONNECTION_OF(sos->handle)->broken)
    return 1;
  rc = SQLNumResultCols(sos->handle->hstmt, &numCols);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLNumResultCols()", sos->storage->world,
                             sos->handle);
    return 1;
  }

  rc = SQLFetch(sos->handle->hstmt);
  if(rc == SQL_NO_DATA_FOUND) {

    if(sos->current_statement)
      librdf_free_statement(sos->current_statement);
    sos->current_statement = NULL;
    if(sos->current_context)
      librdf_free_node(sos->current_context);
    sos->current_context = NULL;
    return 0;
  }
  else if(rc != SQL_SUCCESS && rc != SQL_SUCCESS_WITH_INFO) {
    rdf_virtuoso_ODBC_Errors((char *)"SQLFetch", sos->storage->world,
                             sos->handle);
    return 1;
  }

  /* Get ready for context */
  if(sos->current_context)
    librdf_free_node(sos->current_context);

  sos->current_context = NULL;

  if(sos->query_statement) {
    subject = librdf_statement_get_subject(sos->query_statement);
    predicate = librdf_statement_get_predicate(sos->query_statement);
    object = librdf_statement_get_object(sos->query_statement);
  }

  /* Make sure we have a statement object to return */
  if(!sos->current_statement) {
    sos->current_statement = librdf_new_statement(sos->storage->world);
    if(!sos->current_statement)
      return 1;
  }

  librdf_statement_clear(sos->current_statement);

    /* Query without variables? */
  if(subject && predicate && object && sos->query_context) {
    librdf_statement_set_subject(sos->current_statement,librdf_new_node_from_node(subject));
    librdf_statement_set_predicate(sos->current_statement,librdf_new_node_from_node(predicate));
    librdf_statement_set_object(sos->current_statement,librdf_new_node_from_node(object));
    sos->current_context = librdf_new_node_from_node(sos->query_context);
  } else {
      char * data;
      int is_null;

      colNum = 1;

      if(sos->query_context) {
        sos->current_context = librdf_new_node_from_node(sos->query_context);
      } else {
        data = vGetDataCHAR(sos->storage->world, sos->handle, colNum, &is_null);
        if(!data || is_null)
          return 1;

        sos->current_context = rdf2node(sos->storage, sos->handle, colNum, data);
        LIBRDF_FREE(char*, (char*)data);
        if(!sos->current_context)
          return 1;

        colNum++;
      }

      if(subject) {
        librdf_statement_set_subject(sos->current_statement,librdf_new_node_from_node(subject));
      } else {

        data = vGetDataCHAR(sos->storage->world, sos->handle, colNum, &is_null);
        if(!data || is_null)
          return 1;

        node = rdf2node(sos->storage, sos->handle, colNum, data);
        LIBRDF_FREE(char*, (char*)data);
        if(!node)
          return 1;

        librdf_statement_set_subject(sos->current_statement, node);
        colNum++;
      }

      if(predicate) {
        librdf_statement_set_predicate(sos->current_statement,librdf_new_node_from_node(predicate));
      } else {
        data = vGetDataCHAR(sos->storage->world, sos->handle, colNum, &is_null);
        if(!data || is_null)
          return 1;

        node = rdf2node(sos->storage, sos->handle, colNum, data);
        LIBRDF_FREE(char*, (char*)data);
        if(!node)
          return 1;

        librdf_statement_set_predicate(sos->current_statement, node);
        colNum++;
      }

      if(object) {
        librdf_statement_set_object(sos->current_statement,librdf_new_node_from_node(object));
      } else {
        data = vGetDataCHAR(sos->storage->world, sos->handle, colNum, &is_null);
        if(!data || is_null)
          return 1;

        node = rdf2node(sos->storage, sos->handle, colNum, data);
        LIBRDF_FREE(char*, (char*)data);
        if(!node)
          return 1;

        librdf_statement_set_object(sos->current_statement, node);
      }
  }
  return 0;
}


static int
librdf_storage_virtuoso_find_statements_in_context_next_statement(void* context)
{
  librdf_storage_virtuoso_sos_context* sos = (librdf_storage_virtuoso_sos_context*)context;
  int rc;

  rc = librdf_storage_virtuoso_find_statements_in_context_fetch_statement(sos);
  if(rc) {
    /* End here, as a stream with a map ignores the failure and goes on */
    if(sos->current_statement)
      librdf_free_statement(sos->current_statement);
    sos->current_statement = NULL;
    if(sos->current_context)
      librdf_free_node(sos->current_context);
    sos->current_context = NULL;
  }

  return rc;
}


static void*
librdf_storage_virtuoso_find_statements_in_context_get_statement(void* context,
                                                                 int flags)
{
  librdf_storage_virtuoso_sos_context* sos;
  sos = (librdf_storage_virtuoso_sos_context*)context;

  switch(flags) {
    case LIBRDF_ITERATOR_GET_METHOD_GET_OBJECT:
      return sos->current_statement;

    case LIBRDF_ITERATOR_GET_METHOD_GET_CONTEXT:
      return sos->current_context;

    default:
      LIBRDF_DEBUG2("Unknown flags %d\n", flags);
      return NULL;
  }
}


static void
librdf_storage_virtuoso_find_statements_in_context_finished(void* context)
{
  librdf_storage_virtuoso_sos_context* sos;
  sos = (librdf_storage_virtuoso_sos_context*)context;

  if(sos->handle) {
    if(sos->cursor_open && sos->handle->hstmt)
      SQLCloseCursor(sos->handle->hstmt);
    librdf_storage_virtuoso_release_handle(sos->storage, sos->handle);
  }

  if(sos->current_statement)
    librdf_free_statement(sos->current_statement);

  if(sos->current_context)
    librdf_free_node(sos->current_context);

  if(sos->query_statement)
    librdf_free_statement(sos->query_statement);

  if(sos->query_context)
    librdf_free_node(sos->query_context);

  if(sos->storage)
    librdf_storage_remove_reference(sos->storage);

  LIBRDF_FREE(librdf_storage_virtuoso_sos_context, sos);
}


static librdf_node*
librdf_storage_virtuoso_get_feature(librdf_storage* storage,
                                    librdf_uri* feature)
{
  unsigned char *uri_string;

  if(!feature)
    return NULL;

  uri_string = librdf_uri_as_string(feature);

  if(!uri_string)
    return NULL;

  if(!strcmp((const char*)uri_string, LIBRDF_MODEL_FEATURE_CONTEXTS)) {
    unsigned char value[2];
    sprintf((char*)value, "%d", 1);

    return librdf_new_node_from_typed_literal(storage->world, value, NULL, NULL);
  }

  return NULL;
}


/* methods for iterator for contexts */
static int librdf_storage_virtuoso_get_contexts_end_of_iterator(void* context);
static int librdf_storage_virtuoso_get_contexts_next_context(void* context);
static void* librdf_storage_virtuoso_get_contexts_get_context(void* context, int flags);
static void librdf_storage_virtuoso_get_contexts_finished(void* context);


/*
 * librdf_storage_virtuoso_get_contexts:
 * @storage: the storage
 *
 * Return an iterator with the context nodes present in storage.
 *
 * Return value: a #librdf_iterator or NULL on failure
 **/
static librdf_iterator*
librdf_storage_virtuoso_get_contexts(librdf_storage* storage)
{
  librdf_storage_virtuoso_get_contexts_context* gccontext;
  char find_statement[]="DB.DBA.SPARQL_SELECT_KNOWN_GRAPHS()";
  int rc = 0;
  librdf_iterator *iterator = NULL;

  if(!storage)
    return NULL;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_get_contexts \n");
#endif
  /* Initialize get_contexts context */
  gccontext = LIBRDF_CALLOC(librdf_storage_virtuoso_get_contexts_context*, 1,
                            sizeof(*gccontext));
  if(!gccontext)
    return NULL;


  gccontext->storage = storage;
  librdf_storage_add_reference(gccontext->storage);

  gccontext->current_context = NULL;

  /* Get Virtuoso connection handle */
  gccontext->handle = librdf_storage_virtuoso_get_handle(storage);
  if(!gccontext->handle) {
    librdf_storage_virtuoso_get_contexts_finished((void*)gccontext);
    goto end;
  }

#ifdef VIRTUOSO_STORAGE_DEBUG
  printf("SQL: >>%s<<\n", find_statement);
#endif
#ifdef LIBRDF_DEBUG_SQL
  LIBRDF_DEBUG2("SQL: >>%s<<\n", find_statement);
#endif
  rc = SQLExecDirect(gccontext->handle->hstmt,(SQLCHAR *)find_statement,
                     SQL_NTS);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLExecDirect()", storage->world, gccontext->handle);
    librdf_storage_virtuoso_get_contexts_finished((void*)gccontext);
    goto end;
  }

  gccontext->cursor_open = 1;

  /* Get first context, if any, and initialize iterator */
  if(librdf_storage_virtuoso_get_contexts_next_context(gccontext)) {
    librdf_storage_virtuoso_get_contexts_finished((void*)gccontext);
    goto end;
  }

  if(!gccontext->current_context) {
    librdf_storage_virtuoso_get_contexts_finished((void*)gccontext);
    return librdf_new_empty_iterator(storage->world);
  }

  iterator = librdf_new_iterator(storage->world, 
                                 (void*)gccontext,
                                 &librdf_storage_virtuoso_get_contexts_end_of_iterator,
                                 &librdf_storage_virtuoso_get_contexts_next_context,
                                 &librdf_storage_virtuoso_get_contexts_get_context,
                                 &librdf_storage_virtuoso_get_contexts_finished);

  if(!iterator)
    librdf_storage_virtuoso_get_contexts_finished((void*)gccontext);

end:

  return iterator;
}


static int
librdf_storage_virtuoso_get_contexts_end_of_iterator(void* context)
{
  librdf_storage_virtuoso_get_contexts_context* gccontext;

  gccontext = (librdf_storage_virtuoso_get_contexts_context*)context;

  return gccontext->current_context == NULL;
}


/*
 * librdf_storage_virtuoso_get_contexts_fetch_context:
 * @gccontext: iterator context
 *
 * INTERNAL - Read the next context, or set the current one to NULL at the end
 *
 * Return value: non-zero on failure
 **/
static int
librdf_storage_virtuoso_get_contexts_fetch_context(librdf_storage_virtuoso_get_contexts_context* gccontext)
{
  int rc;
  SQLUSMALLINT colNum;
  short numCols;
  char *data;
  int is_null;

  if(LIBRDF_VIRTUOSO_CONNECTION_OF(gccontext->handle)->broken)
    return 1;
  rc = SQLNumResultCols(gccontext->handle->hstmt, &numCols);
  if(!SQL_SUCCEEDED(rc)) {
    rdf_virtuoso_ODBC_Errors("SQLNumResultCols()", gccontext->storage->world,
                             gccontext->handle);
    return 1;
  }

  rc = SQLFetch(gccontext->handle->hstmt);
  if(rc == SQL_NO_DATA_FOUND) {
    if(gccontext->current_context)
      librdf_free_node(gccontext->current_context);
    gccontext->current_context = NULL;
    return 0;
  } else if(rc != SQL_SUCCESS && rc != SQL_SUCCESS_WITH_INFO) {
    rdf_virtuoso_ODBC_Errors((char *)"SQLFetch", gccontext->storage->world,
                             gccontext->handle);
    return 1;
  }

  /* Free old context node, if allocated */
  if(gccontext->current_context)
    librdf_free_node(gccontext->current_context);
  gccontext->current_context = NULL;

  colNum = 1;
  data = vGetDataCHAR(gccontext->storage->world, gccontext->handle, colNum,
                      &is_null);
  if(!data || is_null)
    return 1;

  gccontext->current_context = rdf2node(gccontext->storage, gccontext->handle,
                                        colNum, data);
  LIBRDF_FREE(char*, (char*)data);
  if(!gccontext->current_context)
    return 1;

  return 0;
}


static int
librdf_storage_virtuoso_get_contexts_next_context(void* context)
{
  librdf_storage_virtuoso_get_contexts_context* gccontext;
  int rc;

  gccontext = (librdf_storage_virtuoso_get_contexts_context*)context;

  rc = librdf_storage_virtuoso_get_contexts_fetch_context(gccontext);
  if(rc) {
    /* End here, as an iterator with a map ignores the failure and goes on */
    if(gccontext->current_context)
      librdf_free_node(gccontext->current_context);
    gccontext->current_context = NULL;
  }

  return rc;
}


static void*
librdf_storage_virtuoso_get_contexts_get_context(void* context, int flags)
{
  librdf_storage_virtuoso_get_contexts_context* gccontext;

  gccontext = (librdf_storage_virtuoso_get_contexts_context*)context;

  return gccontext->current_context;
}


static void
librdf_storage_virtuoso_get_contexts_finished(void* context)
{
  librdf_storage_virtuoso_get_contexts_context* gccontext;

  gccontext = (librdf_storage_virtuoso_get_contexts_context*)context;

  if(gccontext->handle) {
    if(gccontext->cursor_open && gccontext->handle->hstmt)
      SQLCloseCursor(gccontext->handle->hstmt);
    librdf_storage_virtuoso_release_handle(gccontext->storage,
                                           gccontext->handle);
  }

  if(gccontext->current_context)
    librdf_free_node(gccontext->current_context);

  if(gccontext->storage)
    librdf_storage_remove_reference(gccontext->storage);

  LIBRDF_FREE(librdf_storage_virtuoso_get_contexts_context, gccontext);
}


static int
librdf_storage_virtuoso_set_autocommit(librdf_storage* storage,
                                       librdf_storage_virtuoso_connection* handle,
                                       SQLUINTEGER mode)
{
  /* A driver may write a value as wide as SQLULEN, or only part of one */
  SQLULEN actual = 0;
  SQLRETURN rc;

  rc = SQLSetConnectAttr(handle->hdbc, SQL_ATTR_AUTOCOMMIT,
                         (SQLPOINTER)(SQLULEN)mode, 0);
  if(rc == SQL_SUCCESS_WITH_INFO) {
    /* 01S02 allows the driver to substitute a different value. */
    rc = SQLGetConnectAttr(handle->hdbc, SQL_ATTR_AUTOCOMMIT, &actual,
                           sizeof(actual), NULL);
    if(SQL_SUCCEEDED(rc) && actual != (SQLULEN)mode) {
      librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
                 "Virtuoso driver did not set the requested autocommit mode");
      return 1;
    }
    if(!SQL_SUCCEEDED(rc))
      librdf_virtuoso_odbc_errors("SQLGetConnectAttr(hdbc)", storage->world,
                                  handle, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
  } else if(!SQL_SUCCEEDED(rc))
    librdf_virtuoso_odbc_errors("SQLSetConnectAttr(hdbc)", storage->world,
                                handle, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
  return !SQL_SUCCEEDED(rc);
}


/*
 * librdf_storage_virtuoso_transaction_start:
 * @storage: the storage object
 *
 * Start a transaction
 *
 * Return value: non-0 on failure
 **/
static int
librdf_storage_virtuoso_transaction_start(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance *context;
  librdf_storage_virtuoso_connection *handle;
  int rc;

  context = (librdf_storage_virtuoso_instance *)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_transaction_start \n");
#endif

  if(context->transaction_handle) {
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso transaction already started");
    return 1;
  }

  handle = librdf_storage_virtuoso_get_handle(storage);
  if(!handle)
    return 1;

  /* With autocommit on, each change is committed as it is made */
  rc = librdf_storage_virtuoso_set_autocommit(storage, handle, SQL_AUTOCOMMIT_OFF);
  if(rc) {
    handle->broken = 1;
    librdf_storage_virtuoso_release_handle(storage, handle);
    return 1;
  }

  /* The transaction is a user of the connection but not of its statement */
  handle->statement_used = 0;
  handle->transaction_aborted = 0;
  context->transaction_handle = handle;

  /* A rollback of this one could lose what it does not try to commit */
  librdf_storage_virtuoso_retry_literal_types(context);

  return 0;
}


/*
 * librdf_storage_virtuoso_transaction_start_with_handle:
 * @storage: the storage object
 * @handle: the transaction object
 *
 * Start a transaction using an existing external transaction object.
 *
 * Return value: non-0 on failure
 **/
static int
librdf_storage_virtuoso_transaction_start_with_handle(librdf_storage* storage,
                                                      void* handle)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_transaction_start_with_handle \n");
#endif
  return librdf_storage_virtuoso_transaction_start(storage);
}


/*
 * librdf_storage_virtuoso_transaction_end:
 * @storage: the storage object
 * @completion: SQL_COMMIT or SQL_ROLLBACK
 *
 * INTERNAL - End the transaction and release its connection
 *
 * The transaction is over when this returns, even on failure.
 *
 * Return value: non-0 on failure
 **/
static int
librdf_storage_virtuoso_transaction_end(librdf_storage* storage,
                                        SQLSMALLINT completion)
{
  librdf_storage_virtuoso_instance *context;
  librdf_storage_virtuoso_connection *handle;
  int rc;
  int ret = 0;

  context = (librdf_storage_virtuoso_instance *)storage->instance;

  handle = context->transaction_handle;
  if(!handle)
    return 1;

  librdf_storage_virtuoso_retry_literal_types(context);
  context->transaction_handle = NULL;

  if(completion == SQL_COMMIT && (handle->transaction_aborted || handle->broken)) {
    /* A commit could save only the work after a server abort, or a
     * partially cleared graph. */
    librdf_log(storage->world, 0, LIBRDF_LOG_ERROR, LIBRDF_FROM_STORAGE, NULL,
               "Virtuoso cannot safely commit this transaction");
    completion = SQL_ROLLBACK;
    ret = 1;
  }

  rc = SQLEndTran(SQL_HANDLE_DBC, handle->hdbc, completion);
  if(!SQL_SUCCEEDED(rc)) {
    librdf_virtuoso_odbc_errors(completion == SQL_COMMIT ?
                                "SQLEndTran(hdbc,COMMIT)" :
                                "SQLEndTran(hdbc,ROLLBACK)", storage->world,
                                handle, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    ret = 1;

    /* Turning autocommit on commits any open work, so it must be undone */
    if(completion == SQL_COMMIT) {
      rc = SQLEndTran(SQL_HANDLE_DBC, handle->hdbc, SQL_ROLLBACK);
      if(!SQL_SUCCEEDED(rc))
        librdf_virtuoso_odbc_errors("SQLEndTran(hdbc,ROLLBACK)", storage->world,
                                    handle, SQL_HANDLE_DBC, LIBRDF_FROM_STORAGE);
    }
  }

  if(ret || completion != SQL_COMMIT) {
    /* After a restart, the server gives their numbers to others */
    librdf_storage_virtuoso_forget_literal_types(context);
    /* Virtuoso 7 keeps the compiled queries of a connection.  They can have
     * the IDs of datatypes that the rollback removed, and then fail. */
    handle->retired = 1;
  }

  /* Reset only after a successful end.  Reset failure cannot undo a commit. */
  if(!SQL_SUCCEEDED(rc))
    handle->broken = 1;
  else if(!handle->broken)
    handle->broken = librdf_storage_virtuoso_set_autocommit(storage, handle,
                                                           SQL_AUTOCOMMIT_ON);

  /* Retire a bad session even if a result still references its pool slot. */
  if(handle->broken && handle->usage > 1)
    librdf_storage_virtuoso_close_connection(storage, handle);

  librdf_storage_virtuoso_drop_connection_user(storage, handle);

  return ret;
}


/*
 * librdf_storage_virtuoso_transaction_commit:
 * @storage: the storage object
 *
 * Commit a transaction.
 *
 * Return value: non-0 on failure
 **/
static int
librdf_storage_virtuoso_transaction_commit(librdf_storage* storage)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_transaction_commit \n");
#endif

  return librdf_storage_virtuoso_transaction_end(storage, SQL_COMMIT);
}


/*
 * librdf_storage_virtuoso_transaction_rollback:
 * @storage: the storage object
 *
 * Rollback a transaction.
 *
 * Return value: non-0 on failure
 **/
static int
librdf_storage_virtuoso_transaction_rollback(librdf_storage* storage)
{
#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_transaction_rollback \n");
#endif

  return librdf_storage_virtuoso_transaction_end(storage, SQL_ROLLBACK);
}


/*
 * librdf_storage_virtuoso_transaction_get_handle:
 * @storage: the storage object
 *
 * Get the current transaction handle.
 *
 * Return value: non-0 on failure
 **/
static void*
librdf_storage_virtuoso_transaction_get_handle(librdf_storage* storage)
{
  librdf_storage_virtuoso_instance *context;

  context = (librdf_storage_virtuoso_instance *)storage->instance;

#ifdef VIRTUOSO_STORAGE_DEBUG
  fprintf(stderr, "librdf_storage_virtuoso_transaction_get_handle \n");
#endif

  return context->transaction_handle;
}


/**
 * librdf_storage_virtuoso_supports_query:
 * @storage: #librdf_storage object
 * @query: #librdf_query query object
 *
 * Check if a storage system supports a query language.
 *
 * Not implemented.
 *
 * Return value: non-0 if the query is supported.
 **/
static int
librdf_storage_virtuoso_supports_query(librdf_storage* storage,
                                       librdf_query *query)
{
  librdf_uri *uri;

  uri = librdf_new_uri(storage->world,
                       (unsigned char *)"http://www.w3.org/TR/rdf-vsparql-query/");

  if(uri && query->factory->uri && librdf_uri_equals(query->factory->uri, uri)) {
    librdf_free_uri(uri);
    return 1;
  }

  librdf_free_uri(uri);

  if(!strcmp(query->factory->name, "vsparql"))
    return 1;
  else
    return 0;
}


/**
 * librdf_storage_query_execute:
 * @storage: #librdf_storage object
 * @query: #librdf_query query object
 *
 * Run the given query against the storage.
 *
 * Not implemented.
 *
 * Return value: #librdf_query_results or NULL on failure
 **/
static librdf_query_results*
librdf_storage_virtuoso_query_execute(librdf_storage* storage,
                                      librdf_query *query)
{
  librdf_query_results* results;

  results = librdf_query_virtuoso_execute_on_storage(query, storage);
  if(results)
    librdf_query_add_query_result(query, results);
  return results;
}


/* local function to register Virtuoso storage functions */
static void
librdf_storage_virtuoso_register_factory(librdf_storage_factory *factory)
{
  factory->version                              = LIBRDF_STORAGE_INTERFACE_VERSION;
  factory->init					= librdf_storage_virtuoso_init;
  factory->terminate				= librdf_storage_virtuoso_terminate;
  factory->open					= librdf_storage_virtuoso_open;
  factory->close				= librdf_storage_virtuoso_close;
  factory->sync					= librdf_storage_virtuoso_sync;
  factory->size					= librdf_storage_virtuoso_size;
  factory->add_statement			= librdf_storage_virtuoso_add_statement;
  factory->add_statements			= librdf_storage_virtuoso_add_statements;
  factory->remove_statement			= librdf_storage_virtuoso_remove_statement;
  factory->contains_statement			= librdf_storage_virtuoso_contains_statement;
  factory->serialise				= librdf_storage_virtuoso_serialise;
  factory->find_statements			= librdf_storage_virtuoso_find_statements;
  factory->find_statements_with_options		= librdf_storage_virtuoso_find_statements_with_options;
  factory->context_add_statement		= librdf_storage_virtuoso_context_add_statement;
  factory->context_add_statements		= librdf_storage_virtuoso_context_add_statements;
  factory->context_remove_statement		= librdf_storage_virtuoso_context_remove_statement;
  factory->context_remove_statements		= librdf_storage_virtuoso_context_remove_statements;
  factory->context_serialise			= librdf_storage_virtuoso_context_serialise;
  factory->find_statements_in_context		= librdf_storage_virtuoso_find_statements_in_context;
  factory->get_contexts				= librdf_storage_virtuoso_get_contexts;
  factory->get_feature				= librdf_storage_virtuoso_get_feature;
  factory->transaction_start			= librdf_storage_virtuoso_transaction_start;
  factory->transaction_start_with_handle	= librdf_storage_virtuoso_transaction_start_with_handle;
  factory->transaction_commit			= librdf_storage_virtuoso_transaction_commit;
  factory->transaction_rollback			= librdf_storage_virtuoso_transaction_rollback;
  factory->transaction_get_handle		= librdf_storage_virtuoso_transaction_get_handle;
  factory->supports_query			= librdf_storage_virtuoso_supports_query;
  factory->query_execute			= librdf_storage_virtuoso_query_execute;
}


#ifdef MODULAR_LIBRDF

/* Entry point for dynamically loaded storage module */
void
librdf_storage_module_register_factory(librdf_world *world)
{
  librdf_storage_register_factory(world, "virtuoso",
                                  "OpenLink Virtuoso Universal Server store",
                                  &librdf_storage_virtuoso_register_factory);
  /* also register the virtuoso query engine seeing
   * as rdf_query_virtuoso is linked into this module/DSO */
  librdf_init_query_virtuoso(world);
}

#else

/*
 * librdf_init_storage_virtuoso:
 * @world: world object
 * 
 * INTERNAL - initialise the storage_virtuoso module.
 **/
void
librdf_init_storage_virtuoso(librdf_world *world)
{
  librdf_storage_register_factory(world, "virtuoso",
                                  "OpenLink Virtuoso Universal Server store",
                                  &librdf_storage_virtuoso_register_factory);
  /* in the monolithic case virtuoso's query engine is
   * registered separately in librdf_init_query() */
}

#endif
