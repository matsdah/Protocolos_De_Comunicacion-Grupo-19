/**
 * selector.c - un muliplexor de entrada salida
 *
 * Basado en el selector de la cátedra. El grupo reemplazó select(2) por epoll(7)
 * sin cambiar selector.h (decisión 4, contratos.md §10).
 */
#include <stdio.h>  // perror
#include <stdlib.h> // malloc
#include <string.h> // memset
#include <assert.h> // :)
#include <errno.h>  // :)
#include <pthread.h>

#include <stdint.h> // SIZE_MAX
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/signal.h>
#include "selector.h"

#define N(x) (sizeof(x)/sizeof((x)[0]))

#define ERROR_DEFAULT_MSG "something failed"

/** retorna una descripción humana del fallo */
const char *
selector_error(const selector_status status) {
    const char *msg;
    switch(status) {
        case SELECTOR_SUCCESS:
            msg = "Success";
            break;
        case SELECTOR_ENOMEM:
            msg = "Not enough memory";
            break;
        case SELECTOR_MAXFD:
            msg = "Can't handle any more file descriptors";
            break;
        case SELECTOR_IARGS:
            msg = "Illegal argument";
            break;
        case SELECTOR_IO:
            msg = "I/O error";
            break;
        default:
            msg = ERROR_DEFAULT_MSG;
    }
    return msg;
}


static void
wake_handler(const int signal) {
    (void)signal;
    // nada que hacer. está solo para interrumpir la espera
}

// señal a usar para las notificaciones de resolución
static struct selector_init conf;
static sigset_t emptyset, blockset;

selector_status
selector_init(const struct selector_init  *c) {
    memcpy(&conf, c, sizeof(conf));

    // inicializamos el sistema de comunicación entre threads y el selector
    // principal. La técnica se encuentra descripta en
    // "The new pselect() system call" <https://lwn.net/Articles/176911/>
    //  March 24, 2006. epoll_pwait la admite igual que pselect.
    selector_status   ret = SELECTOR_SUCCESS;
    struct sigaction act = {
        .sa_handler = wake_handler,
    };

    // 0. calculamos mascara para evitar que se interrumpa antes de llegar a
    //    la espera
    sigemptyset(&blockset);
    sigaddset  (&blockset, conf.signal);
    if(-1 == sigprocmask(SIG_BLOCK, &blockset, NULL)) {
        ret = SELECTOR_IO;
        goto finally;
    }

    // 1. Registramos una función que atenderá la señal de interrupción
    //    del selector.
    //    Esta interrupción es útil en entornos multi-hilos.

    if (sigaction(conf.signal, &act, 0)) {
        ret = SELECTOR_IO;
        goto finally;
    }
    sigemptyset(&emptyset);

finally:
    return ret;
}

selector_status
selector_close(void) {
    // Nada para liberar.
    // TODO(juan): podriamos reestablecer el handler de la señal.
    return SELECTOR_SUCCESS;
}

// estructuras internas
struct item {
   int                 fd;
   fd_interest         interest;
   const fd_handler   *handler;
   void *              data;
   /** está en el conjunto de epoll: tiene algún interés */
   bool                in_epoll;
   /** distinta en cada registro: viaja en el evento para descartar los viejos */
   uint32_t            generation;
};

/* tarea bloqueante */
struct blocking_job {
    /** selector dueño de la resolucion */
    fd_selector  s;
    /** file descriptor dueño de la resolucion */
    int fd;

    /** datos del trabajo provisto por el usuario */
    void *data;

    /** el siguiente en la lista */
    struct blocking_job *next;
};

/** marca para usar en item->fd para saber que no está en uso */
static const int FD_UNUSED = -1;

/** verifica si el item está usado */
#define ITEM_USED(i) ( ( FD_UNUSED != (i)->fd) )

/** eventos que se leen por llamada a epoll; el resto llega en la siguiente */
#define EVENTS_MAX 1024

struct fdselector {
    // almacenamos en una jump table donde la entrada es el file descriptor.
    // Asumimos que el espacio de file descriptors no va a ser esparso; pero
    // esto podría mejorarse utilizando otra estructura de datos
    struct item    *fds;
    size_t          fd_size;  // cantidad de elementos posibles de fds

    int                 epfd;
    struct epoll_event  events[EVENTS_MAX];
    /** plazo de la espera, en ms */
    int                 timeout_ms;
    uint32_t            next_generation;

    // notificaciónes entre blocking jobs y el selector
    volatile pthread_t      selector_thread;
    /** protege el acceso a resolutions jobs */
    pthread_mutex_t         resolution_mutex;
    /**
     * lista de trabajos blockeantes que finalizaron y que pueden ser
     * notificados.
     */
    struct blocking_job    *resolution_jobs;
};

/**
 * Cantidad máxima de file descriptors. Epoll no tiene FD_SETSIZE; los fds no pasan del
 * límite del proceso (el kernel da el menor libre), y CONFIG_FD_TARGET es 10240.
 */
#define ITEMS_MAX_SIZE      65536

/**
 * determina el tamaño a crecer, generando algo de slack para no tener
 * que realocar constantemente.
 */
static
size_t next_capacity(const size_t n) {
    unsigned bits = 0;
    size_t tmp = n;
    while(tmp != 0) {
        tmp >>= 1;
        bits++;
    }
    tmp = 1UL << bits;

    assert(tmp >= n);
    if(tmp > ITEMS_MAX_SIZE) {
        tmp = ITEMS_MAX_SIZE;
    }

    return tmp + 1;
}

static inline void
item_init(struct item *item) {
    item->fd = FD_UNUSED;
}

/**
 * inicializa los nuevos items. `last' es el indice anterior.
 * asume que ya está blanqueada la memoria.
 */
static void
items_init(fd_selector s, const size_t last) {
    assert(last <= s->fd_size);
    for(size_t i = last; i < s->fd_size; i++) {
        item_init(s->fds + i);
    }
}

/** dato del evento: fd y generación, para reconocer eventos de un registro anterior */
static uint64_t
event_data(const struct item *item) {
    return ((uint64_t)item->generation << 32) | (uint32_t)item->fd;
}

/**
 * Lleva el interés del item al conjunto de epoll. Con OP_NOOP el fd se quita:
 * EPOLLERR y EPOLLHUP llegan aunque no se pidan, y el loop giraría sin parar.
 * Es por nivel, como select.
 */
static selector_status
items_update_epoll(fd_selector s, struct item *item) {
    const fd_interest want = item->interest & (OP_READ | OP_WRITE);

    if(want == OP_NOOP) {
        if(item->in_epoll) {
            // Si falla, el fd ya no estaba: cerrarlo lo quita del conjunto.
            epoll_ctl(s->epfd, EPOLL_CTL_DEL, item->fd, NULL);
            item->in_epoll = false;
        }
        return SELECTOR_SUCCESS;
    }

    struct epoll_event ev = {
        .events = ((want & OP_READ)  ? EPOLLIN  : 0u)
                | ((want & OP_WRITE) ? EPOLLOUT : 0u),
        .data.u64 = event_data(item),
    };
    const int op = item->in_epoll ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
    if(epoll_ctl(s->epfd, op, item->fd, &ev) == -1) {
        return SELECTOR_IO;
    }
    item->in_epoll = true;
    return SELECTOR_SUCCESS;
}

/**
 * garantizar cierta cantidad de elemenos en `fds'.
 * Se asegura de que `n' sea un número que la plataforma donde corremos lo
 * soporta
 */
static selector_status
ensure_capacity(fd_selector s, const size_t n) {
    selector_status ret = SELECTOR_SUCCESS;

    const size_t element_size = sizeof(*s->fds);
    if(n < s->fd_size) {
        // nada para hacer, entra...
        ret = SELECTOR_SUCCESS;
    } else if(n > ITEMS_MAX_SIZE) {
        // me estás pidiendo más de lo que se puede.
        ret = SELECTOR_MAXFD;
    } else if(NULL == s->fds) {
        // primera vez.. alocamos
        const size_t new_size = next_capacity(n);

        s->fds = calloc(new_size, element_size);
        if(NULL == s->fds) {
            ret = SELECTOR_ENOMEM;
        } else {
            s->fd_size = new_size;
            items_init(s, 0);
        }
    } else {
        // hay que agrandar...
        const size_t new_size = next_capacity(n);
        if (new_size > SIZE_MAX/element_size) { // ver MEM07-C
            ret = SELECTOR_ENOMEM;
        } else {
            struct item *tmp = realloc(s->fds, new_size * element_size);
            if(NULL == tmp) {
                ret = SELECTOR_ENOMEM;
            } else {
                s->fds     = tmp;
                const size_t old_size = s->fd_size;
                s->fd_size = new_size;
                // realloc no blanquea lo nuevo
                memset(s->fds + old_size, 0, (new_size - old_size) * element_size);
                items_init(s, old_size);
            }
        }
    }

    return ret;
}

/** el plazo de selector_init en ms; una fracción de ms cuenta como uno entero */
static int
timeout_to_ms(const struct timespec *t) {
    if(t->tv_sec < 0 || t->tv_nsec < 0) {
        return 0;
    }
    const long long ms = (long long)t->tv_sec * 1000 + (t->tv_nsec + 999999) / 1000000;
    return ms > INT32_MAX ? INT32_MAX : (int)ms;
}

fd_selector
selector_new(const size_t initial_elements) {
    size_t size = sizeof(struct fdselector);
    fd_selector ret = malloc(size);
    if(ret != NULL) {
        memset(ret, 0x00, size);
        ret->epfd             = -1;
        ret->timeout_ms       = timeout_to_ms(&conf.select_timeout);
        ret->resolution_jobs  = 0;
        // Se fija una sola vez: si se escribiera en cada iteración, competiría con
        // los hilos que la leen para notificar.
        ret->selector_thread  = pthread_self();
        pthread_mutex_init(&ret->resolution_mutex, 0);
        ret->epfd = epoll_create1(EPOLL_CLOEXEC);
        if(ret->epfd == -1 || 0 != ensure_capacity(ret, initial_elements)) {
            selector_destroy(ret);
            ret = NULL;
        }
    }
    return ret;
}

void
selector_destroy(fd_selector s) {
    // lean ya que se llama desde los casos fallidos de _new.
    if(s != NULL) {
        if(s->fds != NULL) {
            for(size_t i = 0; i < s->fd_size ; i++) {
                if(ITEM_USED(s->fds + i)) {
                    selector_unregister_fd(s, i);
                }
            }
            free(s->fds);
            s->fds     = NULL;
            s->fd_size = 0;
        }
        pthread_mutex_destroy(&s->resolution_mutex);
        struct blocking_job* j = s->resolution_jobs;
        while (j != NULL) {
            struct blocking_job* aux = j;
            j = j->next;
            free(aux);
        }
        if(s->epfd != -1) {
            close(s->epfd);
        }
        free(s);
    }
}

#define INVALID_FD(fd)  ((fd) < 0 || (fd) >= ITEMS_MAX_SIZE)

selector_status
selector_register(fd_selector        s,
                     const int          fd,
                     const fd_handler  *handler,
                     const fd_interest  interest,
                     void *data) {
    selector_status ret = SELECTOR_SUCCESS;
    // 0. validación de argumentos
    if(s == NULL || INVALID_FD(fd) || handler == NULL) {
        ret = SELECTOR_IARGS;
        goto finally;
    }
    // 1. tenemos espacio? (el índice fd tiene que existir)
    size_t ufd = (size_t)fd;
    if(ufd >= s->fd_size) {
        ret = ensure_capacity(s, ufd);
        if(SELECTOR_SUCCESS != ret) {
            goto finally;
        }
    }

    // 2. registración
    struct item * item = s->fds + ufd;
    if(ITEM_USED(item)) {
        ret = SELECTOR_FDINUSE;
        goto finally;
    } else {
        item->fd         = fd;
        item->handler    = handler;
        item->interest   = interest;
        item->data       = data;
        item->in_epoll   = false;
        item->generation = s->next_generation++;

        ret = items_update_epoll(s, item);
        if(ret != SELECTOR_SUCCESS) {
            memset(item, 0x00, sizeof(*item));
            item_init(item);
        }
    }

finally:
    return ret;
}

selector_status
selector_unregister_fd(fd_selector       s,
                       const int         fd) {
    selector_status ret = SELECTOR_SUCCESS;

    if(NULL == s || INVALID_FD(fd) || (size_t)fd >= s->fd_size) {
        ret = SELECTOR_IARGS;
        goto finally;
    }

    struct item *item = s->fds + fd;
    if(!ITEM_USED(item)) {
        ret = SELECTOR_IARGS;
        goto finally;
    }

    // Antes de handle_close, que suele cerrar el fd.
    item->interest = OP_NOOP;
    items_update_epoll(s, item);

    if(item->handler->handle_close != NULL) {
        struct selector_key key = {
            .s    = s,
            .fd   = item->fd,
            .data = item->data,
        };
        item->handler->handle_close(&key);
    }

    memset(item, 0x00, sizeof(*item));
    item_init(item);

finally:
    return ret;
}

selector_status
selector_set_interest(fd_selector s, int fd, fd_interest i) {
    selector_status ret = SELECTOR_SUCCESS;

    if(NULL == s || INVALID_FD(fd) || (size_t)fd >= s->fd_size) {
        ret = SELECTOR_IARGS;
        goto finally;
    }
    struct item *item = s->fds + fd;
    if(!ITEM_USED(item)) {
        ret = SELECTOR_IARGS;
        goto finally;
    }
    const fd_interest old = item->interest;
    item->interest = i;
    ret = items_update_epoll(s, item);
    if(ret != SELECTOR_SUCCESS) {
        item->interest = old;
    }
finally:
    return ret;
}

selector_status
selector_set_interest_key(struct selector_key *key, fd_interest i) {
    selector_status ret;

    if(NULL == key || NULL == key->s || INVALID_FD(key->fd)) {
        ret = SELECTOR_IARGS;
    } else {
        ret = selector_set_interest(key->s, key->fd, i);
    }

    return ret;
}

/**
 * El item del evento, o NULL si es viejo: el fd se desregistró, o se volvió a
 * registrar (otra generación) durante esta misma vuelta.
 */
static struct item *
event_item(fd_selector s, uint64_t data) {
    const uint32_t fd = (uint32_t)data;
    const uint32_t generation = (uint32_t)(data >> 32);
    if(fd >= s->fd_size) {
        return NULL;
    }
    struct item *item = s->fds + fd;
    return ITEM_USED(item) && item->generation == generation ? item : NULL;
}

/**
 * se encarga de manejar los resultados de la espera.
 * se encuentra separado para facilitar el testing
 *
 * Como select: error o cierre llegan como lectura y como escritura, cada uno solo
 * si hay ese interés. Antes de cada handler se vuelve a buscar el item, porque el
 * anterior pudo desregistrarlo o cambiar su interés.
 */
static void
handle_iteration(fd_selector s, int n) {
    struct selector_key key = {
        .s = s,
    };

    for(int i = 0; i < n; i++) {
        const uint64_t data   = s->events[i].data.u64;
        const uint32_t events = s->events[i].events;
        const bool readable = events & (EPOLLIN  | EPOLLERR | EPOLLHUP);
        const bool writable = events & (EPOLLOUT | EPOLLERR | EPOLLHUP);

        struct item *item = event_item(s, data);
        if(item != NULL && readable && (OP_READ & item->interest)) {
            if(0 == item->handler->handle_read) {
                assert(("OP_READ arrived but no handler. bug!" == 0));
            } else {
                key.fd   = item->fd;
                key.data = item->data;
                item->handler->handle_read(&key);
            }
        }

        item = event_item(s, data);
        if(item != NULL && writable && (OP_WRITE & item->interest)) {
            if(0 == item->handler->handle_write) {
                assert(("OP_WRITE arrived but no handler. bug!" == 0));
            } else {
                key.fd   = item->fd;
                key.data = item->data;
                item->handler->handle_write(&key);
            }
        }
    }
}

static void
handle_block_notifications(fd_selector s) {
    struct selector_key key = {
        .s = s,
    };
    // Se desprende la lista antes de llamar a los handlers: si se ejecutaran con
    // el mutex tomado, un handler que espere un lock del hilo que notifica
    // produciría un deadlock.
    pthread_mutex_lock(&s->resolution_mutex);
    struct blocking_job* j = s->resolution_jobs;
    s->resolution_jobs = 0;
    pthread_mutex_unlock(&s->resolution_mutex);

    while (j != NULL) {

        if((size_t)j->fd < s->fd_size) {
            struct item* item = s->fds + j->fd;
            if (ITEM_USED(item)) {
                key.fd = item->fd;
                key.data = item->data;
                item->handler->handle_block(&key);
            }
        }

        struct blocking_job* aux = j;
        j = j->next;
        free(aux);
    }
}


selector_status
selector_notify_block(fd_selector  s,
                 const int    fd) {
    selector_status ret = SELECTOR_SUCCESS;

    // TODO(juan): usar un pool
    struct blocking_job *job = malloc(sizeof(*job));
    if(job == NULL) {
        ret = SELECTOR_ENOMEM;
        goto finally;
    }
    job->s  = s;
    job->fd = fd;

    // encolamos en el selector los resultados
    pthread_mutex_lock(&s->resolution_mutex);
    job->next = s->resolution_jobs;
    s->resolution_jobs = job;
    pthread_mutex_unlock(&s->resolution_mutex);

    // notificamos al hilo principal
    pthread_kill(s->selector_thread, conf.signal);

finally:
    return ret;
}

selector_status
selector_select(fd_selector s) {
    selector_status ret = SELECTOR_SUCCESS;

    const int n = epoll_pwait(s->epfd, s->events, EVENTS_MAX, s->timeout_ms, &emptyset);
    if(-1 == n) {
        if(errno != EINTR) {
            // EINTR: nos interrumpió una señal (por ejemplo, el aviso de un trabajo
            // bloqueante). Cualquier otro error es del selector.
            ret = SELECTOR_IO;
            goto finally;
        }
    } else {
        handle_iteration(s, n);
    }
    handle_block_notifications(s);
finally:
    return ret;
}

int
selector_fd_set_nio(const int fd) {
    int ret = 0;
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1) {
        ret = -1;
    } else {
        if(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
            ret = -1;
        }
    }
    return ret;
}
