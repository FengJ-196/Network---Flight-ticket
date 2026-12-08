#ifndef FLIGHT_MAIL_H
#define FLIGHT_MAIL_H

#include "store.h"

/* Recover interrupted email jobs and start the background delivery thread.
 * Call once at server startup and keep the store open while the worker runs. */
void mail_start(Store *store);

#endif
