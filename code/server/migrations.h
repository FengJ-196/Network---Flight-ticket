#ifndef FLIGHT_MIGRATIONS_H
#define FLIGHT_MIGRATIONS_H
#include <stddef.h>

/* One versioned SQL script. The server compares its filename and checksum with the
 * database history before running any pending scripts. */
typedef struct {
    const char *name, *checksum, *sql;
} Migration;

/* The build driver embeds the scripts in version order and defines their count. */
extern const Migration migrations[];
extern const size_t migration_count;
#endif
