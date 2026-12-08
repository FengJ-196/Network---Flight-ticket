#ifndef FLIGHT_GMAIL_H
#define FLIGHT_GMAIL_H
#include "json.h"
typedef enum { MAIL_SENT, MAIL_RETRY, MAIL_AUTH_NEEDED } Delivery;

/* Return true if the saved OAuth profile can be opened. Google checks its credentials during delivery. */
bool gmail_configured(void);

/* Email one ticket code to the recipient. The result tells the worker whether Gmail
 * accepted the message, the job should be retried, or the sender must authorize again. */
Delivery gmail_send(const char *recipient, const char *ticket);

/* Handle --gmail-authorize, --gmail-migrate, or --gmail-send from argv[1].
 * Return the program exit status (zero on success). The send command reads a JSON job from stdin. */
int gmail_command(int argc, char **argv);
/* Production and offline tests link separate implementations of this transport. */
typedef enum { GOOGLE_TOKEN, GOOGLE_IDENTITY, GOOGLE_SEND } GoogleEndpoint;

/* Request a Google endpoint with an optional bearer token. A NULL body selects GET,
 * otherwise the body is sent by POST. Append the reply to the caller's buffer and
 * return the HTTP status, or zero if the request could not be completed. */
int gmail_request(GoogleEndpoint endpoint, const char *bearer, const char *body, Buffer *response);
#endif
