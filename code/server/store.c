#include "store.h"
#include "crypto.h"
#include "timeutil.h"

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

static const char *const schema[] = {
    "PRAGMA foreign_keys=ON",
    "CREATE TABLE IF NOT EXISTS users("
        "id INTEGER PRIMARY KEY, username TEXT UNIQUE NOT NULL, email TEXT NOT NULL,"
        "salt TEXT NOT NULL, hash TEXT NOT NULL, role TEXT NOT NULL,"
        "balance INTEGER NOT NULL CHECK(balance >= 0))",
    "CREATE TABLE IF NOT EXISTS flights("
        "id TEXT PRIMARY KEY, number TEXT NOT NULL, airline TEXT NOT NULL, origin TEXT NOT NULL,"
        "destination TEXT NOT NULL, depart INTEGER NOT NULL, arrive INTEGER NOT NULL, status TEXT NOT NULL)",
    "CREATE TABLE IF NOT EXISTS inventory("
        "flight TEXT REFERENCES flights(id), class TEXT, price INTEGER NOT NULL,"
        "seats INTEGER NOT NULL CHECK(seats >= 0 AND seats <= capacity), capacity INTEGER NOT NULL,"
        "PRIMARY KEY(flight,class))",
    "CREATE TABLE IF NOT EXISTS bookings("
        "code TEXT PRIMARY KEY, user INTEGER NOT NULL REFERENCES users(id), class TEXT NOT NULL,"
        "passengers TEXT NOT NULL, pax INTEGER NOT NULL, ticket TEXT UNIQUE NOT NULL,"
        "status TEXT NOT NULL, paid INTEGER NOT NULL CHECK(paid >= 0))",
    "CREATE INDEX IF NOT EXISTS bookings_user ON bookings(user)",
    "CREATE TABLE IF NOT EXISTS legs("
        "booking TEXT REFERENCES bookings(code), kind INTEGER, flight TEXT NOT NULL REFERENCES flights(id),"
        "accepted_depart INTEGER NOT NULL, PRIMARY KEY(booking,kind))",
    "CREATE INDEX IF NOT EXISTS legs_flight ON legs(flight)",
    "CREATE TABLE IF NOT EXISTS notifications("
        "id INTEGER PRIMARY KEY, user INTEGER NOT NULL REFERENCES users(id), date INTEGER NOT NULL,"
        "payload TEXT NOT NULL)",
    "CREATE INDEX IF NOT EXISTS notifications_user ON notifications(user,id)",
    "CREATE TABLE IF NOT EXISTS receipts("
        "user INTEGER REFERENCES users(id), id TEXT, type TEXT NOT NULL, request TEXT NOT NULL,"
        "reply TEXT NOT NULL, PRIMARY KEY(user,id))",
    "CREATE TABLE IF NOT EXISTS mail_jobs("
        "id INTEGER PRIMARY KEY, booking TEXT UNIQUE NOT NULL REFERENCES bookings(code),"
        "recipient TEXT NOT NULL, ticket TEXT NOT NULL, status TEXT DEFAULT 'QUEUED',"
        "attempts INTEGER DEFAULT 0, next_attempt INTEGER DEFAULT 0)"
};

static bool seed_flights(Store *store)
{
    Statement *existing = store_query(store, "SELECT 1 FROM flights LIMIT 1", "");
    bool seeded = store_row(store, existing);
    store_end(store, existing);
    if (seeded || store->failed) return !store->failed;

    static const struct {
        const char *id, *number, *airline;
        int hour, minute, duration, price, seats, premium, business;
        bool inbound;
    } flights[] = {
        {"F1001", "VN213", "Vietnam Airlines", 6, 0, 130, 1850000, 40, 2200000, 2800000, false},
        {"F1002", "VJ131", "VietJet Air", 7, 30, 130, 1290000, 35, 0, 0, false},
        {"F1003", "QH201", "Bamboo Airways", 9, 15, 125, 1590000, 28, 0, 0, false},
        {"F1004", "VN215", "Vietnam Airlines", 14, 0, 130, 1750000, 22, 0, 0, false},
        {"F2001", "VN220", "Vietnam Airlines", 18, 0, 130, 1950000, 30, 2300000, 2900000, true},
        {"F2002", "VJ136", "VietJet Air", 19, 30, 125, 1350000, 18, 0, 0, true}
    };
    long long tomorrow = ((time_now() + LOCAL_OFFSET) / DAY_SECONDS + 1) * DAY_SECONDS - LOCAL_OFFSET;
    for (int day = 0; day < 30; ++day) {
        for (size_t i = 0; i < sizeof(flights) / sizeof(flights[0]); ++i) {
            char id[20], date[TIMESTAMP_SIZE];
            long long depart = tomorrow + day * DAY_SECONDS + flights[i].hour * 3600 + flights[i].minute * 60;
            time_format(depart, date);
            if (day == 0) snprintf(id, sizeof(id), "%s", flights[i].id);
            else snprintf(id, sizeof(id), "%s-%.10s", flights[i].id, date);
            const char *origin = flights[i].inbound ? "SGN" : "HAN";
            const char *destination = flights[i].inbound ? "HAN" : "SGN";
            if (!store_write(store, "INSERT INTO flights VALUES(?,?,?,?,?,?,?,'SCHEDULED')", "ssssstt",
                             id, flights[i].number, flights[i].airline, origin, destination, depart,
                             depart + flights[i].duration * 60) ||
                !store_write(store, "INSERT INTO inventory VALUES(?,'ECONOMY',?,?,?)", "siii",
                             id, flights[i].price, flights[i].seats, flights[i].seats)) return false;
            if (flights[i].premium &&
                !store_write(store, "INSERT INTO inventory VALUES(?,'PREMIUM_ECONOMY',?,8,8)", "si",
                             id, flights[i].premium)) return false;
            if (flights[i].business &&
                !store_write(store, "INSERT INTO inventory VALUES(?,'BUSINESS',?,4,4)", "si",
                             id, flights[i].business)) return false;
        }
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
    if (!password || !*password) {
        fputs("Set FLIGHT_ADMIN_PASSWORD before startup to provision the admin account.\n", stderr);
        return true;
    }
    if (strlen(password) < 8 || strlen(password) > 128) {
        fputs("FLIGHT_ADMIN_PASSWORD must be 8 to 128 bytes.\n", stderr);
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
    for (size_t i = 0; i < sizeof(schema) / sizeof(schema[0]); ++i) {
        if (!store_write(store, schema[i], "")) goto fail;
    }
    if (!store_write(store, "BEGIN IMMEDIATE", "") || !seed_flights(store) || !seed_admin(store) ||
        !store_write(store, "COMMIT", "")) goto fail;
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
