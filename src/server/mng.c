#include "mng.h"

#include <sys/socket.h>
#include <unistd.h>

/* STUB(Mats): acepta y cierra en el acto. No exige credenciales. */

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
mng_init(fd_selector s, int listener_fd) {
    if(selector_register(s, listener_fd, &passive_handler, OP_READ, NULL) != SELECTOR_SUCCESS) {
        return false;
    }
    selector = s;
    listener = listener_fd;
    return true;
}

void
mng_stop_accepting(void) {
    if(listener != -1) {
        selector_unregister_fd(selector, listener);
        listener = -1;
    }
}

void
mng_tick(int64_t now_ms) {
    (void)now_ms;
}

void
mng_destroy(void) {
}
