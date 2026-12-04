#include "protocol.h"

#include <string.h>

bool protocol_text(const char *value, size_t minimum, size_t maximum)
{
    if (!value) return false;
    size_t length = strlen(value);
    if (length < minimum || length > maximum) return false;
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f) return false;
    }
    return true;
}

void buffer_envelope(Buffer *frame, const char *type, const char *id, const char *session, const char *date)
{
    buffer_add(frame, "{");
    buffer_string_member(frame, "type", type);
    buffer_string_member(frame, "id", id);
    buffer_string_member(frame, "sessionId", session);
    buffer_string_member(frame, "date", date);
}
