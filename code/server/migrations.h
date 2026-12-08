#ifndef FLIGHT_MIGRATIONS_H
#define FLIGHT_MIGRATIONS_H
#include <stddef.h>
typedef struct {
    const char *name, *checksum, *sql;
} Migration;
extern const Migration migrations[];
extern const size_t migration_count;
#endif
