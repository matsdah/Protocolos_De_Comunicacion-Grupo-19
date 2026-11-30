#include "copy.h"

#include "conn.h"

/* STUB(Santi): termina el túnel en el acto. */

void
copy_init(struct conn *c) {
    (void)c;
}

unsigned
copy_read(struct conn *c, int fd) {
    (void)c;
    (void)fd;
    return CONN_DONE;
}

unsigned
copy_write(struct conn *c, int fd) {
    (void)c;
    (void)fd;
    return CONN_DONE;
}
