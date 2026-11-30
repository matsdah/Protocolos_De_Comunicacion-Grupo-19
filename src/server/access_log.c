#include "access_log.h"

/* STUB(Mats): no escribe nada. */

bool
access_log_init(const char *path) {
    (void)path;
    return true;
}

void
access_log_destroy(void) {
}

void
access_log_write(enum access_event event, const struct access_info *info) {
    (void)event;
    (void)info;
}

void
access_log_flush(void) {
}
