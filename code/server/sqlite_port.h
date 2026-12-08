#ifndef FLIGHT_SQLITE_PORT_H
#define FLIGHT_SQLITE_PORT_H
#include "store.h"
#include <string.h>
#ifdef _WIN32
/* Windows ships SQLite in winsqlite3.dll. Load it without an SDK import library. */
#define SQLITE_OK 0
#define SQLITE_ROW 100
#define SQLITE_DONE 101
#define SQLITE_OPEN_READWRITE 0x02
#define SQLITE_OPEN_CREATE 0x04
#define SQLITE_OPEN_FULLMUTEX 0x10000
#define SQLITE_TRANSIENT ((void (*)(void *))-1)

/* Each entry names a function supplied by SQLite. DECLARE uses the list to create
 * function pointers, and LOAD fills them from the DLL. The server uses them as follows:
 *
 * sqlite3_open_v2       Open the database with the requested access and creation flags.
 * sqlite3_exec          Execute a SQL script, including multiple migration statements.
 * sqlite3_close         Close the database connection.
 * sqlite3_busy_timeout  Set how long SQLite waits for a database lock, in milliseconds.
 * sqlite3_errmsg        Read the connection's latest error message.
 * sqlite3_prepare_v2    Compile SQL into a statement ready for binding and execution.
 * sqlite3_bind_text     Supply a string for a numbered SQL parameter (starting at 1).
 * sqlite3_bind_int64    Supply a signed 64-bit integer for a SQL parameter.
 * sqlite3_bind_null     Supply SQL NULL for a parameter.
 * sqlite3_step          Advance execution to the next row, completion, or an error.
 * sqlite3_finalize      Release the prepared statement.
 * sqlite3_column_int64  Read a zero-based column of the current row as an integer.
 * sqlite3_column_text   Borrow the current column's UTF-8 text from SQLite. */
#define SQLITE_SYMBOLS(X) \
    X(int, sqlite3_open_v2, (const char *, Database **, int, const char *)) \
    X(int, sqlite3_exec, (Database *, const char *, int (*)(void *, int, char **, char **), void *, char **)) \
    X(int, sqlite3_close, (Database *)) \
    X(int, sqlite3_busy_timeout, (Database *, int)) \
    X(const char *, sqlite3_errmsg, (Database *)) \
    X(int, sqlite3_prepare_v2, (Database *, const char *, int, Statement **, const char **)) \
    X(int, sqlite3_bind_text, (Statement *, int, const char *, int, void (*)(void *))) \
    X(int, sqlite3_bind_int64, (Statement *, int, long long)) \
    X(int, sqlite3_bind_null, (Statement *, int)) \
    X(int, sqlite3_step, (Statement *)) \
    X(int, sqlite3_finalize, (Statement *)) \
    X(long long, sqlite3_column_int64, (Statement *, int)) \
    X(const unsigned char *, sqlite3_column_text, (Statement *, int))

#define DECLARE(result, name, arguments) static result (__cdecl *name) arguments;
SQLITE_SYMBOLS(DECLARE)
#undef DECLARE

static HMODULE sqlite_module;
/* Load the system SQLite DLL. Return true when every function pointer above is ready. */
static bool load_sqlite(void)
{
    sqlite_module = LoadLibraryExW(L"winsqlite3.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!sqlite_module) return false;
#define LOAD(result, name, arguments) \
    do { \
        FARPROC symbol = GetProcAddress(sqlite_module, #name); \
        if (!symbol) return false; \
        memcpy(&name, &symbol, sizeof(name)); \
    } while (0);
    SQLITE_SYMBOLS(LOAD)
#undef LOAD
    return true;
}
#else
#include <sqlite3.h>
#endif

#endif
