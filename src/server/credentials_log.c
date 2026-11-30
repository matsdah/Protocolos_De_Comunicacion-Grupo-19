#include "credentials_log.h"

/* STUB(Mats): segunda entrega. */

bool
credentials_log_init(const char *path) {
    (void)path;
    return true;
}

void
credentials_log_destroy(void) {
}

void
credentials_log_write(const struct access_info *conn, const char *protocol,
                      const char *user, const char *pass, bool accepted) {
    (void)conn;
    (void)protocol;
    (void)user;
    (void)pass;
    (void)accepted;
}

void
credentials_log_flush(void) {
}
