#ifndef FLIGHT_FORMS_H
#define FLIGHT_FORMS_H

#include "json.h"

typedef enum {
    REGISTER, LOGIN, LOGOUT, SEARCH, BOOK, LIST, GET, CANCEL, CHANGE, PRINT, UPDATE, INBOX
} Action;

typedef struct {
    char id[65], description[152];
} Suggestion;

typedef struct {
    Suggestion *items;
    size_t count;
} Suggestions;

typedef struct {
    Suggestions outbound, tickets;
} RecentResults;

bool fill_request(Action action, Buffer *body, const RecentResults *recent);
void show_demo_hint(void);

#endif
