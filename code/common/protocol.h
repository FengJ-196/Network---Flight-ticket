#ifndef FLIGHT_PROTOCOL_H
#define FLIGHT_PROTOCOL_H

#include "json.h"

bool protocol_text(const char *value, size_t minimum, size_t maximum);
/* Start a frame. The caller appends response-specific fields and data, then closes the object. */
void buffer_envelope(Buffer *frame, const char *type, const char *id, const char *session, const char *date);

#endif
