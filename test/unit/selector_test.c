/**
 * selector_test.c - pruebas de selector.c. Origen: cátedra (Juan F. Codagnone).
 */
#include <check.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>

#define INITIAL_SIZE ((size_t) 1024)

// para poder testear las funciones estaticas
#include "selector.c"

START_TEST(test_selector_error) {
    const selector_status data[] = {
        SELECTOR_SUCCESS,
        SELECTOR_ENOMEM,
        SELECTOR_MAXFD,
        SELECTOR_IARGS,
        SELECTOR_IO,
    };
    // verifica que `selector_error' tiene mensajes especificos
    for(unsigned i = 0 ; i < N(data); i++) {
        ck_assert_str_ne(ERROR_DEFAULT_MSG, selector_error(data[i]));
    }
}
END_TEST

START_TEST(test_next_capacity) {
    const size_t data[] = {
         0,  1,
         1,  2,
         2,  4,
         3,  4,
         4,  8,
         7,  8,
         8, 16,
        15, 16,
        31, 32,
        16, 32,
        ITEMS_MAX_SIZE, ITEMS_MAX_SIZE,
        ITEMS_MAX_SIZE + 1, ITEMS_MAX_SIZE,
    };
    for(unsigned i = 0; i < N(data) / 2; i++ ) {
        ck_assert_uint_eq(data[i * 2 + 1] + 1, next_capacity(data[i*2]));
    }
}
END_TEST

START_TEST(test_ensure_capacity) {
    fd_selector s = selector_new(0);
    for(size_t i = 0; i < s->fd_size; i++) {
        ck_assert_int_eq(FD_UNUSED, s->fds[i].fd);
    }

    size_t n = 1;
    ck_assert_int_eq(SELECTOR_SUCCESS, ensure_capacity(s, n));
    ck_assert_uint_ge(s->fd_size, n);

    n = 10;
    ck_assert_int_eq(SELECTOR_SUCCESS, ensure_capacity(s, n));
    ck_assert_uint_ge(s->fd_size, n);

    const size_t last_size = s->fd_size;
    n = ITEMS_MAX_SIZE + 1;
    ck_assert_int_eq(SELECTOR_MAXFD, ensure_capacity(s, n));
    ck_assert_uint_eq(last_size, s->fd_size);

    for(size_t i = 0; i < s->fd_size; i++) {
        ck_assert_int_eq(FD_UNUSED, s->fds[i].fd);
    }

    selector_destroy(s);

    ck_assert_ptr_null(selector_new(ITEMS_MAX_SIZE + 1));
}
END_TEST

// callbacks de prueba
static void *data_mark = (void *)0x0FF1CE;
static unsigned destroy_count = 0;
static void
destroy_callback(struct selector_key *key) {
    ck_assert_ptr_nonnull(key->s);
    ck_assert_int_ge(key->fd, 0);
    ck_assert_int_lt(key->fd, ITEMS_MAX_SIZE);

    ck_assert_ptr_eq(data_mark, key->data);
    destroy_count++;
}

START_TEST(test_selector_register_fd) {
    destroy_count = 0;
    fd_selector s = selector_new(INITIAL_SIZE);
    ck_assert_ptr_nonnull(s);

    ck_assert_uint_eq(SELECTOR_IARGS,   selector_register(0, -1, 0, 0, data_mark));

    const struct fd_handler h = {
        .handle_read   = NULL,
        .handle_write  = NULL,
        .handle_close  = destroy_callback,
    };
    // Sin interés no se agrega a epoll: el fd no necesita estar abierto.
    int fd = ITEMS_MAX_SIZE - 1;
    ck_assert_uint_eq(SELECTOR_SUCCESS,
                      selector_register(s, fd, &h, 0, data_mark));
    const struct item *item = s->fds + fd;
    ck_assert_int_eq (fd,         item->fd);
    ck_assert_ptr_eq (&h,         item->handler);
    ck_assert_uint_eq(0,          item->interest);
    ck_assert_ptr_eq (data_mark,  item->data);
    ck_assert(!item->in_epoll);

    selector_destroy(s);
    // destroy desregistró?
    ck_assert_uint_eq(1,          destroy_count);

}
END_TEST

START_TEST(test_selector_register_unregister_register) {
    destroy_count = 0;
    fd_selector s = selector_new(INITIAL_SIZE);
    ck_assert_ptr_nonnull(s);

    const struct fd_handler h = {
        .handle_read   = NULL,
        .handle_write  = NULL,
        .handle_close  = destroy_callback,
    };
    int fd = ITEMS_MAX_SIZE - 1;
    ck_assert_uint_eq(SELECTOR_SUCCESS,
                      selector_register(s, fd, &h, 0, data_mark));
    const uint32_t first_generation = s->fds[fd].generation;
    ck_assert_uint_eq(SELECTOR_SUCCESS,
                      selector_unregister_fd(s, fd));

    const struct item *item = s->fds + fd;
    ck_assert_int_eq (FD_UNUSED,  item->fd);
    ck_assert_ptr_eq (0x00,       item->handler);
    ck_assert_uint_eq(0,          item->interest);
    ck_assert_ptr_eq (0x00,       item->data);

    ck_assert_uint_eq(SELECTOR_SUCCESS,
                      selector_register(s, fd, &h, 0, data_mark));
    item = s->fds + fd;
    ck_assert_int_eq (fd,         item->fd);
    ck_assert_ptr_eq (&h,         item->handler);
    ck_assert_uint_eq(0,          item->interest);
    ck_assert_ptr_eq (data_mark,  item->data);
    ck_assert_uint_ne(first_generation, item->generation);

    selector_destroy(s);
    ck_assert_uint_eq(2,          destroy_count);

}
END_TEST

/* ---- epoll: pruebas con descriptores reales ---------------------------------- */

#define WAIT_MS 50

static fd_selector
new_selector_sized(size_t initial) {
    const struct selector_init c = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = WAIT_MS * 1000 * 1000 },
    };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_init(&c));
    fd_selector s = selector_new(initial);
    ck_assert_ptr_nonnull(s);
    return s;
}

static fd_selector
new_selector(void) {
    return new_selector_sized(INITIAL_SIZE);
}

/** pipe con un byte para leer: p[0] queda legible */
static void
readable_pipe(int p[2]) {
    ck_assert_int_eq(0, pipe(p));
    ck_assert_int_eq(1, write(p[1], "x", 1));
}

static int64_t
now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct counts {
    unsigned read, write, block, close;
};

static void count_read (struct selector_key *k) { ((struct counts *)k->data)->read++;  }
static void count_write(struct selector_key *k) { ((struct counts *)k->data)->write++; }
static void count_block(struct selector_key *k) { ((struct counts *)k->data)->block++; }
static void count_close(struct selector_key *k) { ((struct counts *)k->data)->close++; }

static const struct fd_handler counting = {
    .handle_read  = count_read,
    .handle_write = count_write,
    .handle_block = count_block,
    .handle_close = count_close,
};

START_TEST(test_read_event) {
    fd_selector s = new_selector();
    int p[2];
    readable_pipe(p);
    struct counts c = { 0 };

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(0, c.write);

    // Por nivel, como select: sin leer el byte, vuelve a avisar.
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(2, c.read);

    selector_destroy(s);
    ck_assert_uint_eq(1, c.close);
    close(p[0]);
    close(p[1]);
}
END_TEST

START_TEST(test_noop_leaves_epoll) {
    fd_selector s = new_selector();
    int p[2];
    readable_pipe(p);
    struct counts c = { 0 };

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_NOOP, &c));
    ck_assert(!s->fds[p[0]].in_epoll);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(0, c.read);

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_set_interest(s, p[0], OP_READ));
    ck_assert(s->fds[p[0]].in_epoll);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_set_interest(s, p[0], OP_NOOP));
    ck_assert(!s->fds[p[0]].in_epoll);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);

    selector_destroy(s);
    close(p[0]);
    close(p[1]);
}
END_TEST

START_TEST(test_read_and_write_interest) {
    fd_selector s = new_selector();
    int sv[2];
    ck_assert_int_eq(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    ck_assert_int_eq(1, write(sv[1], "x", 1));
    struct counts c = { 0 };

    ck_assert_int_eq(SELECTOR_SUCCESS,
                     selector_register(s, sv[0], &counting, OP_READ | OP_WRITE, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(1, c.write);

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_set_interest(s, sv[0], OP_WRITE));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(2, c.write);

    selector_destroy(s);
    close(sv[0]);
    close(sv[1]);
}
END_TEST

/** El otro extremo cerró: el aviso llega como lectura o como escritura, según el interés. */
START_TEST(test_hangup) {
    fd_selector s = new_selector();
    int sv[2];
    ck_assert_int_eq(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    close(sv[1]);
    struct counts c = { 0 };

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, sv[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(0, c.write);

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_set_interest(s, sv[0], OP_WRITE));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(1, c.write);

    selector_destroy(s);
    close(sv[0]);
}
END_TEST

/** Solo HUP o solo ERR, sin IN ni OUT: igual se atienden. */
START_TEST(test_hangup_or_error_alone) {
    fd_selector s = new_selector();
    struct counts c = { 0 };

    // Lectura de un pipe vacío sin escritor: solo EPOLLHUP.
    int r[2];
    ck_assert_int_eq(0, pipe(r));
    close(r[1]);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, r[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_set_interest(s, r[0], OP_NOOP));

    // Escritura en un pipe lleno sin lector: solo EPOLLERR.
    int w[2];
    ck_assert_int_eq(0, pipe(w));
    ck_assert_int_eq(0, selector_fd_set_nio(w[1]));
    char junk[4096] = { 0 };
    while(write(w[1], junk, sizeof(junk)) > 0) {
        continue;
    }
    close(w[0]);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, w[1], &counting, OP_WRITE, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(1, c.write);

    selector_destroy(s);
    close(r[0]);
    close(w[1]);
}
END_TEST

START_TEST(test_timeout_without_events) {
    fd_selector s = new_selector();
    int p[2];
    ck_assert_int_eq(0, pipe(p));
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));

    const int64_t start = now_ms();
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    const int64_t elapsed = now_ms() - start;
    ck_assert_int_ge(elapsed, WAIT_MS - 5);
    ck_assert_int_lt(elapsed, WAIT_MS * 10);
    ck_assert_uint_eq(0, c.read);

    selector_destroy(s);
    close(p[0]);
    close(p[1]);
}
END_TEST

/** Una fracción de ms no se redondea a 0: eso sería no esperar nada. */
START_TEST(test_timeout_rounds_up) {
    const struct selector_init half_ms = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 0, .tv_nsec = 500 * 1000 },
    };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_init(&half_ms));
    fd_selector s = selector_new(INITIAL_SIZE);
    ck_assert_ptr_nonnull(s);

    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    clock_gettime(CLOCK_MONOTONIC, &b);
    const int64_t us = (b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000;
    ck_assert_int_ge(us, 900);

    selector_destroy(s);
}
END_TEST

/* ---- Desregistrar durante una vuelta ------------------------------------------ */

static int         victim_fd;
static int         replacement_fd;
static struct counts replacement_counts;
static unsigned    killer_calls;

static void
close_fd(struct selector_key *key) {
    close(key->fd);
}

static const struct fd_handler closing = {
    .handle_read  = count_read,
    .handle_close = close_fd,
};

static const struct fd_handler replacement = {
    .handle_read  = count_read,
    .handle_write = count_write,
};

/** El primero que se atiende desregistra (y cierra) al otro y ocupa su número. */
static void
kill_other(struct selector_key *key) {
    if(killer_calls++ > 0) {
        return;     // sigue legible en las vueltas siguientes
    }
    const int other = key->fd == victim_fd ? replacement_fd : victim_fd;
    selector_unregister_fd(key->s, other);

    int p[2];
    readable_pipe(p);
    // pipe() da el menor número libre: el del fd recién cerrado.
    replacement_fd = p[0] == other ? p[0] : -1;
    if(replacement_fd != -1) {
        selector_register(key->s, p[0], &replacement, OP_READ, &replacement_counts);
    }
    close(p[1]);
}

static const struct fd_handler killer = {
    .handle_read  = kill_other,
    .handle_close = close_fd,
};

START_TEST(test_unregistered_during_iteration) {
    fd_selector s = new_selector();
    // Los extremos de escritura quedan abiertos: así el único número libre al crear
    // el reemplazo es el del fd desregistrado.
    int a[2], b[2];
    readable_pipe(a);
    readable_pipe(b);
    killer_calls = 0;
    replacement_counts = (struct counts) { 0 };

    // Los dos están listos en la misma vuelta: el que se atiende segundo no debe
    // recibir su evento, ni dárselo al fd que ocupó su número.
    victim_fd      = a[0];
    replacement_fd = b[0];
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, a[0], &killer, OP_READ, NULL));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, b[0], &killer, OP_READ, NULL));

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, killer_calls);
    ck_assert_msg(replacement_fd != -1, "no se reutilizó el número del fd cerrado");
    ck_assert_uint_eq(0, replacement_counts.read);

    // En la vuelta siguiente el nuevo fd sí recibe su propio evento.
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, replacement_counts.read);

    selector_destroy(s);
    if(replacement_fd != -1) {
        close(replacement_fd);
    }
    close(a[1]);
    close(b[1]);
}
END_TEST

START_TEST(test_closing_handler_unregisters) {
    fd_selector s = new_selector();
    int p[2];
    readable_pipe(p);
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &closing, OP_READ, &c));
    // handle_close cierra el fd: tiene que haber salido antes de epoll.
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_unregister_fd(s, p[0]));
    ck_assert_int_eq(SELECTOR_IARGS, selector_unregister_fd(s, p[0]));
    ck_assert_int_eq(SELECTOR_IARGS, selector_set_interest(s, p[0], OP_READ));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(0, c.read);
    selector_destroy(s);
    close(p[1]);
}
END_TEST

/** El handler de lectura reemplaza su propio fd por otro con el mismo número. */
static struct counts self_counts;
static int           self_replacement = -1;

static void
replace_self(struct selector_key *key) {
    const int old = key->fd;
    selector_unregister_fd(key->s, old);
    int sv[2];
    ck_assert_int_eq(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    close(sv[1]);
    self_replacement = sv[0];
    if(sv[0] == old) {
        selector_register(key->s, sv[0], &replacement, OP_WRITE, &self_counts);
    }
}

static const struct fd_handler self_replacing = {
    .handle_read  = replace_self,
    .handle_write = count_write,
    .handle_close = close_fd,
};

START_TEST(test_read_handler_replaces_itself) {
    fd_selector s = new_selector();
    int sv[2];
    ck_assert_int_eq(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    ck_assert_int_eq(1, write(sv[1], "x", 1));
    self_counts = (struct counts) { 0 };
    struct counts c = { 0 };

    // Legible y escribible en la misma vuelta: la escritura era del fd viejo.
    ck_assert_int_eq(SELECTOR_SUCCESS,
                     selector_register(s, sv[0], &self_replacing, OP_READ | OP_WRITE, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_int_eq(sv[0], self_replacement);
    ck_assert_uint_eq(0, c.write);
    ck_assert_uint_eq(0, self_counts.write);

    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, self_counts.write);

    selector_destroy(s);
    close(self_replacement);
    close(sv[1]);
}
END_TEST

/** Registrar un fd alto agranda la tabla (realloc) en medio de la vuelta. */
#define GROWN_FD 40

static void
grow_table(struct selector_key *key) {
    struct counts *c = key->data;
    c->read++;
    ck_assert_int_eq(GROWN_FD, dup2(key->fd, GROWN_FD));
    ck_assert_int_eq(SELECTOR_SUCCESS,
                     selector_register(key->s, GROWN_FD, &counting, OP_NOOP, c));
}

static const struct fd_handler growing = {
    .handle_read  = grow_table,
    .handle_write = count_write,
};

START_TEST(test_handler_grows_table) {
    fd_selector s = new_selector_sized(8);
    const size_t before = s->fd_size;
    ck_assert_uint_lt(before, GROWN_FD);
    int sv[2];
    ck_assert_int_eq(0, socketpair(AF_UNIX, SOCK_STREAM, 0, sv));
    ck_assert_int_eq(1, write(sv[1], "x", 1));
    struct counts c = { 0 };

    ck_assert_int_eq(SELECTOR_SUCCESS,
                     selector_register(s, sv[0], &growing, OP_READ | OP_WRITE, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_gt(s->fd_size, before);
    ck_assert_uint_eq(1, c.read);
    ck_assert_uint_eq(1, c.write);

    selector_destroy(s);
    close(GROWN_FD);
    close(sv[0]);
    close(sv[1]);
}
END_TEST

/* ---- Errores y límites ------------------------------------------------------- */

START_TEST(test_register_closed_fd_fails) {
    fd_selector s = new_selector();
    int p[2];
    ck_assert_int_eq(0, pipe(p));
    close(p[0]);
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_IO, selector_register(s, p[0], &counting, OP_READ, &c));
    // No queda registrado a medias.
    ck_assert(!ITEM_USED(s->fds + p[0]));
    selector_destroy(s);
    ck_assert_uint_eq(0, c.close);
    close(p[1]);
}
END_TEST

START_TEST(test_register_twice) {
    fd_selector s = new_selector();
    int p[2];
    ck_assert_int_eq(0, pipe(p));
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_FDINUSE, selector_register(s, p[0], &counting, OP_READ, &c));
    selector_destroy(s);
    close(p[0]);
    close(p[1]);
}
END_TEST

/** Desregistrar sin cerrar el fd lo saca de epoll: se puede volver a registrar. */
START_TEST(test_unregister_keeps_fd_reusable) {
    fd_selector s = new_selector();
    int p[2];
    readable_pipe(p);
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_unregister_fd(s, p[0]));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    selector_destroy(s);
    close(p[0]);
    close(p[1]);
}
END_TEST

/** Si epoll rechaza el cambio, el interés queda como estaba. */
START_TEST(test_set_interest_failure_keeps_interest) {
    fd_selector s = new_selector();
    int p[2];
    ck_assert_int_eq(0, pipe(p));
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_READ, &c));
    close(p[0]);    // a espaldas del selector
    ck_assert_int_eq(SELECTOR_IO, selector_set_interest(s, p[0], OP_WRITE));
    ck_assert_int_eq(OP_READ, s->fds[p[0]].interest);
    selector_destroy(s);
    close(p[1]);
}
END_TEST

/** El fd igual a la capacidad actual ya no entra: hay que agrandar. */
START_TEST(test_register_at_capacity) {
    fd_selector s = new_selector_sized(8);
    const int edge = (int)s->fd_size;
    int p[2];
    readable_pipe(p);
    ck_assert_int_eq(edge, dup2(p[0], edge));
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, edge, &counting, OP_READ, &c));
    ck_assert_uint_gt(s->fd_size, (size_t)edge);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    selector_destroy(s);
    close(edge);
    close(p[0]);
    close(p[1]);
}
END_TEST

/** Con select, un fd >= FD_SETSIZE (1024) no se podía usar. */
START_TEST(test_fd_above_fd_setsize) {
    struct rlimit rl;
    ck_assert_int_eq(0, getrlimit(RLIMIT_NOFILE, &rl));
    const int high = 3000;
    if(rl.rlim_cur <= (rlim_t)high) {
        rl.rlim_cur = rl.rlim_max == RLIM_INFINITY || rl.rlim_max > (rlim_t)high + 1
                    ? (rlim_t)high + 1 : rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
    int p[2];
    readable_pipe(p);
    if(dup2(p[0], high) != high) {
        close(p[0]);
        close(p[1]);
        return;     // el entorno no deja abrir un fd tan alto
    }
    close(p[0]);

    fd_selector s = new_selector();
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, high, &counting, OP_READ, &c));
    ck_assert_uint_gt(s->fd_size, (size_t)high);
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
    ck_assert_uint_eq(1, c.read);
    selector_destroy(s);
    close(high);
    close(p[1]);
}
END_TEST

/* ---- Trabajos bloqueantes ------------------------------------------------------ */

struct notifier {
    fd_selector s;
    int         fd;
};

static void *
notify_later(void *arg) {
    struct notifier *n = arg;
    nanosleep(&(struct timespec) { .tv_nsec = 20 * 1000 * 1000 }, NULL);
    selector_notify_block(n->s, n->fd);
    return NULL;
}

START_TEST(test_notify_block_wakes_up) {
    // Plazo largo: si la señal no interrumpiera la espera, tardaría 2 s.
    const struct selector_init conf_long = {
        .signal         = SIGALRM,
        .select_timeout = { .tv_sec = 2 },
    };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_init(&conf_long));
    fd_selector s = selector_new(INITIAL_SIZE);
    ck_assert_ptr_nonnull(s);

    int p[2];
    ck_assert_int_eq(0, pipe(p));
    struct counts c = { 0 };
    ck_assert_int_eq(SELECTOR_SUCCESS, selector_register(s, p[0], &counting, OP_NOOP, &c));

    struct notifier n = { .s = s, .fd = p[0] };
    pthread_t t;
    ck_assert_int_eq(0, pthread_create(&t, NULL, notify_later, &n));

    const int64_t start = now_ms();
    int64_t elapsed = 0;
    while(c.block == 0 && elapsed < 3000) {
        ck_assert_int_eq(SELECTOR_SUCCESS, selector_select(s));
        elapsed = now_ms() - start;
    }
    pthread_join(t, NULL);
    ck_assert_uint_eq(1, c.block);
    ck_assert_int_lt(elapsed, 1000);

    selector_destroy(s);
    close(p[0]);
    close(p[1]);
}
END_TEST

static Suite *
suite(void) {
    Suite *s  = suite_create("nio");
    TCase *tc = tcase_create("nio");

    tcase_add_test(tc, test_next_capacity);
    tcase_add_test(tc, test_selector_error);
    tcase_add_test(tc, test_ensure_capacity);
    tcase_add_test(tc, test_selector_register_fd);
    tcase_add_test(tc, test_selector_register_unregister_register);
    tcase_add_test(tc, test_read_event);
    tcase_add_test(tc, test_noop_leaves_epoll);
    tcase_add_test(tc, test_read_and_write_interest);
    tcase_add_test(tc, test_hangup);
    tcase_add_test(tc, test_hangup_or_error_alone);
    tcase_add_test(tc, test_timeout_without_events);
    tcase_add_test(tc, test_timeout_rounds_up);
    tcase_add_test(tc, test_unregistered_during_iteration);
    tcase_add_test(tc, test_closing_handler_unregisters);
    tcase_add_test(tc, test_read_handler_replaces_itself);
    tcase_add_test(tc, test_handler_grows_table);
    tcase_add_test(tc, test_register_closed_fd_fails);
    tcase_add_test(tc, test_register_twice);
    tcase_add_test(tc, test_unregister_keeps_fd_reusable);
    tcase_add_test(tc, test_set_interest_failure_keeps_interest);
    tcase_add_test(tc, test_register_at_capacity);
    tcase_add_test(tc, test_fd_above_fd_setsize);
    tcase_add_test(tc, test_notify_block_wakes_up);
    suite_add_tcase(s, tc);

    return s;
}

int
main(void) {
    SRunner *sr = srunner_create(suite());
    // CK_ENV: como CK_NORMAL, salvo que CK_VERBOSITY indique otra cosa.
    srunner_run_all(sr, CK_ENV);
    const int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
