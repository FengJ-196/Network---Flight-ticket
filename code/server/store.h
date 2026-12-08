#ifndef FLIGHT_STORE_H
#define FLIGHT_STORE_H

#include "net.h"

typedef struct sqlite3 Database;
typedef struct sqlite3_stmt Statement;
typedef struct {
    Database *db;
    Mutex lock;
    bool failed;
} Store;

/* Open or create the database at path and apply pending migrations.
 * Return true when the database is ready to handle requests. */
bool store_open(Store *store, const char *path);

/* Close the database connection and release the Windows SQLite library if loaded. */
void store_close(Store *store);

/* Acquire exclusive access to the shared store and clear its previous error flag. */
void store_lock(Store *store);

/* Release the store after the current thread finishes its database operations. */
void store_unlock(Store *store);

/* Prepare SQL and bind each ? using one character in parameters: 's' for a string
 * (a null pointer binds SQL NULL), 'i' for int, and 't' for long long. Use "" for no
 * parameters. Return NULL on failure. Read rows with store_row and finish with store_end. */
Statement *store_query(Store *store, const char *sql, const char *parameters, ...);

/* Bind parameters as in store_query, run a command such as INSERT or UPDATE, and
 * release its statement. Return true when execution completes without returning rows. */
bool store_write(Store *store, const char *sql, const char *parameters, ...);

/* Advance to the next result row. False means there are no more rows or an error
 * occurred. Check store->failed to distinguish a database error from an empty result. */
bool store_row(Store *store, Statement *statement);

/* Release a prepared statement, including when the caller stops reading rows early. */
void store_end(Store *store, Statement *statement);

/* Read a zero-based column of the current row as text. SQL NULL gives a null pointer.
 * SQLite owns the string. Copy it before advancing or ending the statement if needed later. */
const char *store_text(Statement *statement, int column);

/* Read a zero-based column of the current row as a signed 64-bit integer. */
long long store_int(Statement *statement, int column);

/* Check the email address format accepted at registration. This is a local syntax check. */
bool email_address(const char *text);

#endif
