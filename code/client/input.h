#ifndef FLIGHT_INPUT_H
#define FLIGHT_INPUT_H

#include "json.h"

typedef enum { INPUT_OK, INPUT_BACK, INPUT_END } InputResult;
InputResult input_line(const char *prompt, bool secret, Buffer *line);

InputResult input_text(const char *label, char *value, size_t capacity);

#endif
