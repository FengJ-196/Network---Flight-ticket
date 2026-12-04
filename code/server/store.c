#include "store.h"
#include "crypto.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

static void store_error(Store *store)
{
    if (!store->failed) fprintf(stderr, "Database error: %s\n", sqlite3_errmsg(store->db));
    store->failed = true;
}

void store_lock(Store *store)
{
    mutex_lock(&store->lock);
    store->failed = false;
}

void store_unlock(Store *store) { mutex_unlock(&store->lock); }

static Statement *prepare(Store *store, const char *sql, const char *parameters, va_list values)
{
    Statement *statement = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &statement, NULL) != SQLITE_OK) {
        store_error(store);
        return NULL;
    }
    for (int i = 1; *parameters; ++i, ++parameters) {
        int result;
        if (*parameters == 's') {
            const char *text = va_arg(values, const char *);
            result = text ? sqlite3_bind_text(statement, i, text, -1, SQLITE_TRANSIENT)
                          : sqlite3_bind_null(statement, i);
        } else {
            long long value = *parameters == 'i' ? va_arg(values, int) : va_arg(values, long long);
            result = sqlite3_bind_int64(statement, i, value);
        }
        if (result != SQLITE_OK) {
            store_error(store);
            store_end(store, statement);
            return NULL;
        }
    }
    return statement;
}

Statement *store_query(Store *store, const char *sql, const char *parameters, ...)
{
    va_list values;
    va_start(values, parameters);
    Statement *statement = prepare(store, sql, parameters, values);
    va_end(values);
    return statement;
}

bool store_write(Store *store, const char *sql, const char *parameters, ...)
{
    va_list values;
    va_start(values, parameters);
    Statement *statement = prepare(store, sql, parameters, values);
    va_end(values);
    if (!statement) return false;
    bool ok = sqlite3_step(statement) == SQLITE_DONE;
    if (!ok) store_error(store);
    store_end(store, statement);
    return ok;
}

bool store_row(Store *store, Statement *statement)
{
    if (!statement) return false;
    int result = sqlite3_step(statement);
    if (result != SQLITE_ROW && result != SQLITE_DONE) store_error(store);
    return result == SQLITE_ROW;
}

void store_end(Store *store, Statement *statement)
{
    if (statement && sqlite3_finalize(statement) != SQLITE_OK) store_error(store);
}

const char *store_text(Statement *statement, int column)
{
    return (const char *)sqlite3_column_text(statement, column);
}

long long store_int(Statement *statement, int column) { return sqlite3_column_int64(statement, column); }

typedef struct {
    const char *name, *checksum, *sql;
} Migration;

static const Migration migrations[] = {
#include "migrations.inc"
};

static bool migrate(Store *store)
{
    if (!store_write(store, "CREATE TABLE IF NOT EXISTS schema_migrations("
                            "version INTEGER PRIMARY KEY, name TEXT NOT NULL, checksum TEXT NOT NULL)", "")) return false;
    const size_t count = sizeof(migrations) / sizeof(migrations[0]);
    Statement *history = store_query(store, "SELECT version,name,checksum FROM schema_migrations ORDER BY version", "");
    size_t applied = 0;
    while (store_row(store, history)) {
        long long version = store_int(history, 0);
        if (applied >= count || version != (long long)applied + 1 ||
            strcmp(store_text(history, 1), migrations[applied].name) ||
            strcmp(store_text(history, 2), migrations[applied].checksum)) {
            fprintf(stderr, "Database migration history differs at V%03lld. Use the matching server build.\n", version);
            store_end(store, history);
            return false;
        }
        ++applied;
    }
    store_end(store, history);
    if (store->failed) return false;
    for (size_t i = applied; i < count; ++i) {
        const Migration *migration = &migrations[i];
        if (sqlite3_exec(store->db, migration->sql, NULL, NULL, NULL) != SQLITE_OK) {
            fprintf(stderr, "Migration %s failed: %s\n", migration->name, sqlite3_errmsg(store->db));
            return false;
        }
        if (!store_write(store, "INSERT INTO schema_migrations(version,name,checksum) VALUES(?,?,?)",
                         "iss", (int)i + 1, migration->name, migration->checksum)) return false;
    }
    return true;
}

static bool seed_admin(Store *store)
{
    Statement *existing = store_query(store, "SELECT role FROM users WHERE username='admin'", "");
    bool present = store_row(store, existing);
    bool admin = present && strcmp(store_text(existing, 0), "ADMIN") == 0;
    store_end(store, existing);
    if (present || store->failed) return admin && !store->failed;
    const char *password = getenv("FLIGHT_ADMIN_PASSWORD");
    if (!password || !*password) return true;
    if (!password_has_text(password)) {
        fputs("FLIGHT_ADMIN_PASSWORD must contain a non-whitespace character.\n", stderr);
        return false;
    }
    char salt[2 * SALT_BYTES + 1], hash[2 * HASH_BYTES + 1];
    return random_hex(salt, SALT_BYTES) && password_hash(password, salt, hash) &&
           store_write(store, "INSERT INTO users(username,email,salt,hash,role,balance)"
                              "VALUES('admin','',?,?,'ADMIN',0)", "ss", salt, hash);
}

bool store_open(Store *store, const char *path)
{
#ifdef _WIN32
    if (!load_sqlite()) {
        fputs("Could not load Windows SQLite (winsqlite3.dll).\n", stderr);
        store_close(store);
        return false;
    }
#endif
    if (sqlite3_open_v2(path, &store->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                       SQLITE_OPEN_FULLMUTEX, NULL) != SQLITE_OK ||
        sqlite3_busy_timeout(store->db, 3000) != SQLITE_OK) {
        fprintf(stderr, "Cannot open database: %s\n", store->db ? sqlite3_errmsg(store->db) : path);
        store_close(store);
        return false;
    }
    if (!store_write(store, "PRAGMA foreign_keys=ON", "") || !store_write(store, "BEGIN IMMEDIATE", "")) goto fail;
    if (!migrate(store) || !seed_admin(store) || !store_write(store, "COMMIT", "")) {
        store_write(store, "ROLLBACK", "");
        goto fail;
    }
    return true;

fail:
    store_close(store);
    return false;
}

void store_close(Store *store)
{
    if (store->db) sqlite3_close(store->db);
    store->db = NULL;
#ifdef _WIN32
    if (sqlite_module) FreeLibrary(sqlite_module);
    sqlite_module = NULL;
#endif
}

bool email_address(const char *text)
{
    if (!text || strlen(text) > 254) return false;
    const char *at = strchr(text, '@');
    if (!at || at == text || at - text > 64 || text[0] == '.' || at[-1] == '.') return false;
    if (strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-") !=
        (size_t)(at - text)) return false;
    const char *domain = at + 1;
    const char *dot = strchr(domain, '.');
    size_t length = strlen(domain);
    if (!dot || dot == domain || dot[1] == '\0' || domain[length - 1] == '.' ||
        strspn(domain, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-") != length)
        return false;
    return !strstr(text, "..");
}
