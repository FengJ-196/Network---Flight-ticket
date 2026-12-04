#ifndef FLIGHT_TIMEUTIL_H
#define FLIGHT_TIMEUTIL_H

#include <stdbool.h>

#define TIMESTAMP_SIZE 26
#define DAY_SECONDS 86400LL
#define LOCAL_OFFSET (7 * 3600)

long long time_now(void);
bool time_date(const char *text, long long *local_day);
bool time_birth_date(const char *text);
bool time_timestamp(const char *text, long long *epoch);
void time_format(long long epoch, char result[TIMESTAMP_SIZE]);

#endif
