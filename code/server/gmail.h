#ifndef FLIGHT_GMAIL_H
#define FLIGHT_GMAIL_H
#include "json.h"
typedef enum { MAIL_SENT, MAIL_RETRY, MAIL_AUTH_NEEDED } Delivery;
bool gmail_configured(void);
Delivery gmail_send(const char *recipient, const char *ticket);
int gmail_command(int argc, char **argv);
/* Production and offline tests link separate implementations of this transport. */
typedef enum { GOOGLE_TOKEN, GOOGLE_IDENTITY, GOOGLE_SEND } GoogleEndpoint;
int gmail_request(GoogleEndpoint endpoint, const char *bearer, const char *body, Buffer *response);
#endif
