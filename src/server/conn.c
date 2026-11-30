#include "conn.h"

#include <unistd.h>

/* STUB(Santi): acepta y cierra en el acto. */

static fd_selector selector;
static int         listener = -1;

static void
passive_accept(struct selector_key *key) {
    const int fd = accept(key->fd, NULL, NULL);
    if(fd != -1) {
        close(fd);
    }
}

static const struct fd_handler passive_handler = {
    .handle_read = passive_accept,
};

bool
conn_init(fd_selector s, int listener_fd) {
    if(selector_register(s, listener_fd, &passive_handler, OP_READ, NULL) != SELECTOR_SUCCESS) {
        return false;
    }
    selector = s;
    listener = listener_fd;
    return true;
}

void
conn_stop_accepting(void) {
    if(listener != -1) {
        selector_unregister_fd(selector, listener);
        listener = -1;
    }
}

void
conn_tick(int64_t now_ms) {
    (void)now_ms;
}

unsigned
conn_count(void) {
    return 0;
}

void
conn_destroy_all(void) {
}

bool
conn_attach_origin(struct conn *c, int fd) {
    (void)c;
    close(fd);
    return false;
}

void
conn_detach_origin(struct conn *c) {
    (void)c;
}

void
conn_set_deadline(struct conn *c, int64_t ms) {
    (void)c;
    (void)ms;
}

void
conn_access_info(const struct conn *c, struct access_info *out) {
    (void)c;
    *out = (struct access_info) { 0 };
}
