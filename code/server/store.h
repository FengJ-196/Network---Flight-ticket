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

bool store_open(Store *store, const char *path);
void store_close(Store *store);
void store_lock(Store *store);
void store_unlock(Store *store);

/* Parameters use s for a string/SQL NULL, i for int, and t for long long. */
Statement *store_query(Store *store, const char *sql, const char *parameters, ...);
bool store_write(Store *store, const char *sql, const char *parameters, ...);
bool store_row(Store *store, Statement *statement);
void store_end(Store *store, Statement *statement);
const char *store_text(Statement *statement, int column);
long long store_int(Statement *statement, int column);

bool email_address(const char *text);

#endif
