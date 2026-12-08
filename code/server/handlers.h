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

/* Dispatch one client command. data is the token index of the request's data object in doc.
 * Fill reply with the outcome and return the session ID for the response (possibly NULL).
 * The ID belongs to the request or session. The caller releases reply->data after sending. */
const char *handle_request(Store *store, Session *session, const Json *doc, const char *type,
                           const char *id, const char *session_id, int data, Reply *reply);
/* Check the command's spelling: 1 to 32 uppercase ASCII letters or underscores.
 * handle_request separately checks whether the server implements that command. */
bool command_name(const char *name);

/* Append the next pending NOTIFY message for this user, if any. Advance the session's
 * notification cursor when the message is built. The caller sends the buffer over the socket. */
void notifications_after(Store *store, Session *session, Buffer *frames);

#endif
