#include "timeutil.h"

#include <string.h>
#include <time.h>

long long time_now(void) { return (long long)time(NULL); }

static int decimal(const char *text, int length)
{
    int value = 0;
    for (int i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') return -1;
        value = value * 10 + text[i] - '0';
    }
    return value;
}

static int leap_days(int year) { return year / 4 - year / 100 + year / 400; }

static bool calendar(const char *text, long long *day)
{
    static const int days_before_month[] = {0, 31, 59, 90, 120, 151, 181,
                                            212, 243, 273, 304, 334, 365};
    int year = decimal(text, 4), month = decimal(text + 5, 2), date = decimal(text + 8, 2);
    if (year < 1900 || month < 1 || month > 12 || date < 1 || text[4] != '-' || text[7] != '-')
        return false;
    bool leap = leap_days(year) != leap_days(year - 1);
    int month_length = days_before_month[month] - days_before_month[month - 1];
    if (date > month_length + (month == 2 && leap)) return false;
    *day = (year - 1970) * 365LL + leap_days(year - 1) - leap_days(1969) +
           days_before_month[month - 1] + (month > 2 && leap) + date - 1;
    return true;
}

bool time_date(const char *text, long long *local_day)
{
    return text && strlen(text) == 10 && calendar(text, local_day);
}

bool time_birth_date(const char *text)
{
    long long day;
    return time_date(text, &day) && day <= (time_now() + LOCAL_OFFSET) / DAY_SECONDS;
}

bool time_timestamp(const char *text, long long *epoch)
{
    long long day;
    if (!text || strlen(text) < 20 || !calendar(text, &day) || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':') return false;
    int hour = decimal(text + 11, 2), minute = decimal(text + 14, 2), second = decimal(text + 17, 2);
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
    const char *zone = text + 19;
    if (*zone == '.') {
        const char *first_digit = ++zone;
        while (*zone >= '0' && *zone <= '9') ++zone;
        if (zone == first_digit) return false;
    }
    int offset = 0;
    if (strcmp(zone, "Z") != 0) {
        if (strlen(zone) != 6 || (*zone != '+' && *zone != '-') || zone[3] != ':') return false;
        int hours = decimal(zone + 1, 2), minutes = decimal(zone + 4, 2);
        if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) return false;
        offset = (hours * 3600 + minutes * 60) * (*zone == '+' ? 1 : -1);
    }
    *epoch = day * DAY_SECONDS + hour * 3600 + minute * 60 + second - offset;
    return true;
}

void time_format(long long epoch, char result[TIMESTAMP_SIZE])
{
    time_t local = (time_t)(epoch + LOCAL_OFFSET);
    struct tm parts;
#ifdef _WIN32
    bool converted = gmtime_s(&parts, &local) == 0;
#else
    bool converted = gmtime_r(&local, &parts) != NULL;
#endif
    if (converted && strftime(result, 20, "%Y-%m-%dT%H:%M:%S", &parts) == 19)
        memcpy(result + 19, "+07:00", 7);
    else
        result[0] = '\0';
}
