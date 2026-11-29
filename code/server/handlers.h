#ifndef FLIGHT_HANDLERS_H
#define FLIGHT_HANDLERS_H

#include "store.h"

#define SESSION_SIZE 49
#define TYPE_SIZE 33
#define ID_SIZE 65

typedef struct {
    long long user, notification_cursor;
    bool admin;
    char token[SESSION_SIZE];
} Session;

typedef struct {
    const char *code, *message, *field;
    Buffer data;
    bool close;
} Reply;

const char *handle_request(Store *store, Session *session, const Json *doc, const char *type,
                           const char *id, const char *session_id, int data, Reply *reply);
bool command_name(const char *name);
void notifications_after(Store *store, Session *session, Buffer *frames);

#endif
