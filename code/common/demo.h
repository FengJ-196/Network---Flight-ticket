#ifndef FLIGHT_DEMO_H
#define FLIGHT_DEMO_H

#define DEMO_START "2026-12-05"
#define DEMO_END "2027-02-28"
#define DEMO_EXAMPLE_DATE "2027-01-15"

static const struct { const char *code, *name; } vietnam_airports[] = {
#include "airports.inc"
};
#define AIRPORT_COUNT (sizeof(vietnam_airports) / sizeof(vietnam_airports[0]))

#endif
