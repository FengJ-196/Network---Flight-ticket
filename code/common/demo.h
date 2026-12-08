#ifndef FLIGHT_DEMO_H
#define FLIGHT_DEMO_H
#include <stddef.h>

#define DEMO_START "2026-12-05"
#define DEMO_END "2027-02-28"
#define DEMO_EXAMPLE_DATE "2027-01-15"

typedef struct { const char *code, *name; } Airport;
#define AIRPORT_COUNT ((size_t)23)
extern const Airport vietnam_airports[AIRPORT_COUNT];

#endif
