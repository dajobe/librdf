/* -*- Mode: c; c-basic-offset: 2 -*-
 *
 * rdf_storage_virtuoso_internal.h - RDF Storage using Virtuoso interface definition
 *
 * Copyright (C) 2008, Openlink Software http://www.openlinksw.com/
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
 */
#ifndef _RDF_STORAGE_VIRTUOSO_INTERNAL_H
#define _RDF_STORAGE_VIRTUOSO_INTERNAL_H

typedef enum {
  VIRTUOSO_CONNECTION_CLOSED = 0,
  VIRTUOSO_CONNECTION_OPEN = 1,
  VIRTUOSO_CONNECTION_BUSY = 2
} librdf_storage_virtuoso_connection_status;


typedef struct librdf_storage_virtuoso_connection_s  librdf_storage_virtuoso_connection;


struct librdf_storage_virtuoso_connection_s {
   /* A ODBC connection */
   librdf_storage_virtuoso_connection_status status;
   HENV henv;
   HDBC hdbc;
   HSTMT hstmt;
   short numCols;

  /* Number of users of a busy connection.  A transaction is one, and so is
   * each operation, stream, iterator or query using the connection in it.
   */
  int usage;
  /* Non-0 if a commit can no longer save the entire transaction */
  int transaction_aborted;
  /* Non-0 if the connection must be closed rather than used again */
  int broken;
  /* Non-0 if its users can go on, but it must be closed after the last one */
  int retired;
  /* Non-0 if its errors are not logged, as there is another way to go on.
   * If this is 1, those that end the connection or its transaction are. */
  int quiet;
  /* Non-0 while a user of the connection has its statement, hstmt */
  int statement_used;

  /* A transaction has one connection for all its users.  One of them at a
   * time uses the connection as its handle.  Each other gets a handle that
   * has a statement of its own: these are the statements of a connection,
   * and such a handle has the connection as its owner.  The usage and the
   * flags after it are only kept in the connection.
   */
  librdf_storage_virtuoso_connection *owner;
  librdf_storage_virtuoso_connection *statements;
  librdf_storage_virtuoso_connection *next;

  void (*v_release_connection)(librdf_storage* storage, librdf_storage_virtuoso_connection *handle);
  librdf_node* (*v_rdf2node)(librdf_storage *storage, librdf_storage_virtuoso_connection *handle, int col, char *data);
  char* (*v_GetDataCHAR)(librdf_world *world, librdf_storage_virtuoso_connection *handle, int col, int *is_null);
  int (*v_GetDataINT)(librdf_world *world, librdf_storage_virtuoso_connection *handle, int col, int *is_null, int *val);
};


/* The connection that has the usage and error flags of a handle */
#define LIBRDF_VIRTUOSO_CONNECTION_OF(handle) \
  ((handle)->owner ? (handle)->owner : (handle))


/* Included here, as a file without it would use the ODBC functions directly */
#include <signal.h>
#ifdef SIGPIPE
/* The calls in which Virtuoso's driver can raise SIGPIPE if the server is gone.
 * These hold it back.  SQLGetData() is not one of them.  It writes to the
 * server only for a LONG VARCHAR value, which is not supported here, and only
 * the second write to a lost connection raises the signal.  After the first,
 * SQLFetch() already fails.  Holding the signal back in SQLGetData() too would
 * slow down reading, as that is called often. */
SQLRETURN librdf_virtuoso_driver_connect(SQLHDBC hdbc, SQLHWND window, SQLCHAR* in, SQLSMALLINT in_length, SQLCHAR* out, SQLSMALLINT out_size, SQLSMALLINT* out_length, SQLUSMALLINT completion);
SQLRETURN librdf_virtuoso_set_connect_attr(SQLHDBC hdbc, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER length);
SQLRETURN librdf_virtuoso_exec_direct(SQLHSTMT hstmt, SQLCHAR* text, SQLINTEGER length);
SQLRETURN librdf_virtuoso_fetch(SQLHSTMT hstmt);
SQLRETURN librdf_virtuoso_close_cursor(SQLHSTMT hstmt);
SQLRETURN librdf_virtuoso_free_stmt(SQLHSTMT hstmt, SQLUSMALLINT option);
SQLRETURN librdf_virtuoso_free_handle(SQLSMALLINT type, SQLHANDLE handle);
SQLRETURN librdf_virtuoso_end_tran(SQLSMALLINT type, SQLHANDLE handle, SQLSMALLINT completion);
SQLRETURN librdf_virtuoso_disconnect(SQLHDBC hdbc);

#define SQLDriverConnect(hdbc, window, in, in_length, out, out_size, out_length, completion) \
  librdf_virtuoso_driver_connect(hdbc, window, in, in_length, out, out_size, out_length, completion)
#define SQLSetConnectAttr(hdbc, attribute, value, length) \
  librdf_virtuoso_set_connect_attr(hdbc, attribute, value, length)
#define SQLExecDirect(hstmt, text, length) \
  librdf_virtuoso_exec_direct(hstmt, text, length)
#define SQLFetch(hstmt) librdf_virtuoso_fetch(hstmt)
#define SQLCloseCursor(hstmt) librdf_virtuoso_close_cursor(hstmt)
#define SQLFreeStmt(hstmt, option) librdf_virtuoso_free_stmt(hstmt, option)
#define SQLFreeHandle(type, handle) librdf_virtuoso_free_handle(type, handle)
#define SQLEndTran(type, handle, completion) \
  librdf_virtuoso_end_tran(type, handle, completion)
#define SQLDisconnect(hdbc) librdf_virtuoso_disconnect(hdbc)
#endif


void librdf_virtuoso_odbc_errors(const char *where, librdf_world *world,
                                 librdf_storage_virtuoso_connection *handle,
                                 SQLSMALLINT type, librdf_log_facility facility);
librdf_storage_virtuoso_connection* librdf_storage_virtuoso_get_handle(librdf_storage* storage);
librdf_query_results* librdf_query_virtuoso_execute_on_storage(librdf_query* query, librdf_storage* storage);


typedef int vquery_results_type;

#define VQUERY_RESULTS_UNKNOWN   0
#define VQUERY_RESULTS_BINDINGS  1
#define VQUERY_RESULTS_BOOLEAN   2
#define VQUERY_RESULTS_GRAPH     4
#define VQUERY_RESULTS_SYNTAX    8


typedef struct
{
  librdf_query *query;        /* librdf query object */
  char *language;            /* rasqal query language name to use */
  unsigned char *query_string;
  librdf_uri *uri;           /* base URI or NULL */

  librdf_storage_virtuoso_connection *vc;
  librdf_storage *storage;
  int result_users;
  int failed;
  int eof;
  short numCols;
  short offset;
  int limit;
  vquery_results_type result_type;
  int row_count;

  char **colNames;
  librdf_node **colValues;
} librdf_query_virtuoso_context;


#define LIBRDF_VIRTUOSO_CONTEXT_DSN_SIZE 4096

typedef struct {
  /* Virtuoso connection parameters */
  librdf_storage *storage;
  librdf_node *current;

  librdf_storage_virtuoso_connection **connections;
  int connections_count;

  char *model_name;
  char *user;
  char *password;
  char *dsn;
  char *host;
  char *database;
  char *charset;
  char *conn_str;

  /* if inserts should be optimized by locking and index optimizations */
  int bulk;
  int merge;

  /* Languages and datatypes of literals by their number in the database, and
   * the names of those that it has.  NULL if empty.  Emptied by a rollback,
   * which can remove them from it, and by a new connection. */
  librdf_hash* h_lang;
  librdf_hash* h_type;
  librdf_hash* h_registered;
  /* New ones that could not be committed, and since when, or 0.  Do not try
   * those again until some time after that, or until a transaction starts or
   * ends.  If register_blocked is set, do not try any other either. */
  librdf_hash* h_unregistered;
  time_t register_failed;
  int register_blocked;

  librdf_world *world;

  librdf_storage_virtuoso_connection *transaction_handle;

  /* for output connection DSN from SQLDriverConnect() as called by
   * librdf_storage_virtuoso_get_handle() 
   */
  UCHAR outdsn[LIBRDF_VIRTUOSO_CONTEXT_DSN_SIZE];
} librdf_storage_virtuoso_instance;


typedef struct {
  librdf_storage *storage;
  librdf_statement *current_statement;
  librdf_statement *query_statement;
  librdf_storage_virtuoso_connection *handle;
  int cursor_open;

  librdf_node *query_context;
  librdf_node *current_context;

} librdf_storage_virtuoso_sos_context;


typedef struct {
  librdf_storage *storage;
  librdf_node *current_context;
  librdf_storage_virtuoso_connection *handle;
  int cursor_open;

} librdf_storage_virtuoso_get_contexts_context;



/******************* Virtuoso ODBC Extensions *******************/

/* See
 * http://docs.openlinksw.com/virtuoso/odbcimplementation.html#virtodbcsparql
 */


/*
 *  ODBC extensions for SQLGetDescField
 */
#define SQL_DESC_COL_DV_TYPE		1057L
#define SQL_DESC_COL_DT_DT_TYPE		1058L
#define SQL_DESC_COL_LITERAL_ATTR	1059L
#define SQL_DESC_COL_BOX_FLAGS		1060L
#define SQL_DESC_COL_LITERAL_LANG       1061L
#define SQL_DESC_COL_LITERAL_TYPE       1062L

/*
 *  Virtuoso - ODBC SQL_DESC_COL_DV_TYPE
 */
#define VIRTUOSO_DV_DATE		129
#define VIRTUOSO_DV_DATETIME		211
#define VIRTUOSO_DV_DOUBLE_FLOAT	191
#define VIRTUOSO_DV_IRI_ID		243
#define VIRTUOSO_DV_LONG_INT		189
#define VIRTUOSO_DV_NUMERIC		219
#define VIRTUOSO_DV_RDF			246
#define VIRTUOSO_DV_SINGLE_FLOAT	190
#define VIRTUOSO_DV_STRING		182
#define VIRTUOSO_DV_TIME		210
#define VIRTUOSO_DV_TIMESTAMP		128
#define VIRTUOSO_DV_TIMESTAMP_OBJ	208


/*
 *  Virtuoso - ODBC SQL_DESC_COL_DT_DT_TYPE
 */
#define VIRTUOSO_DT_TYPE_DATETIME	1
#define VIRTUOSO_DT_TYPE_DATE		2
#define VIRTUOSO_DT_TYPE_TIME		3


/*
 *  Virtuoso - ODBC SQL_DESC_COL_BOX_FLAGS
 */
#define VIRTUOSO_BF_IRI			0x1
#define VIRTUOSO_BF_UTF8                0x2
#define VIRTUOSO_BF_DEFAULT_ENC         0x4

#endif
