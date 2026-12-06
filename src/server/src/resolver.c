/**
 * resolver.c - resolución de nombres sin bloquear el selector. Dueño: Tony.
 */
#include "resolver.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

/**
 * Pool de hilos para getaddrinfo (decisión 5). Las reglas están en resolver.h; acá, cómo
 * se cumplen.
 *
 * Todo el estado vive en un `struct pool` en memoria dinámica, con su propio mutex. Lo
 * referencian resolver_init/resolver_destroy y cada hilo, y lo libera el último que lo
 * suelta (`refs`). Así un hilo que resolver_destroy() dejó suelto (pthread_detach) porque
 * estaba dentro de getaddrinfo puede volver más tarde, aunque ya exista otro pool: usa el
 * pool con el que nació, ve `stopping`, libera su resultado y termina sin tocar el selector.
 *
 * Estados de un job: QUEUED (en la cola, nadie lo tomó), RUNNING (un hilo está en
 * getaddrinfo; el job es de ese hilo) y DONE (resultado publicado en la lista `done`; se
 * avisó o se está avisando al selector). Cada job sale exactamente una vez: con
 * resolver_take (DONE), resolver_cancel (QUEUED) o resolver_destroy (QUEUED y DONE; los
 * RUNNING los libera su hilo).
 */

enum job_state {
    JOB_QUEUED,
    JOB_RUNNING,
    JOB_DONE,
};

struct pool;

struct resolver_job {
    struct pool          *pool;
    enum job_state        state;
    /** QUEUED: cola (FIFO). DONE: lista `done`. Doble enlace para sacarlo en O(1) */
    struct resolver_job  *prev, *next;
    fd_selector           s;
    int                   fd;
    char                  service[sizeof("65535")];
    int                   error;
    struct addrinfo      *result;
    /** copia del host (regla 2: nada apunta a la conexión) */
    char                  host[];
};

struct worker {
    struct pool *pool;
    pthread_t    thread;
    /** dentro de getaddrinfo: resolver_destroy() no lo puede esperar */
    bool         busy;
    /** lo decide pool_stop() con el mutex tomado: join si estaba ocioso */
    bool         join;
};

struct job_list {
    struct resolver_job *head, *tail;
};

struct pool {
    pthread_mutex_t  mutex;
    /** hay trabajo o hay que terminar */
    pthread_cond_t   work;
    bool             stopping;
    struct job_list  queue;
    unsigned         queued;
    unsigned         queue_max;
    struct job_list  done;
    /** referencias: resolver_init/destroy más cada hilo vivo */
    unsigned         refs;
    unsigned         nworkers;
    struct worker   *workers;
};

/** el pool en uso; NULL si no hay */
static struct pool *current;

/* ---- listas (con el mutex del pool tomado) -------------------------------------- */

static void
list_push(struct job_list *l, struct resolver_job *j) {
    j->next = NULL;
    j->prev = l->tail;
    if(l->tail != NULL) {
        l->tail->next = j;
    } else {
        l->head = j;
    }
    l->tail = j;
}

static void
list_remove(struct job_list *l, struct resolver_job *j) {
    if(j->prev != NULL) {
        j->prev->next = j->next;
    } else {
        l->head = j->next;
    }
    if(j->next != NULL) {
        j->next->prev = j->prev;
    } else {
        l->tail = j->prev;
    }
    j->prev = j->next = NULL;
}

static void
job_free(struct resolver_job *j) {
    if(j->result != NULL) {
        freeaddrinfo(j->result);
    }
    free(j);
}

/** libera todos los jobs de una lista. Con el mutex tomado */
static void
list_free(struct job_list *l) {
    while(l->head != NULL) {
        struct resolver_job *j = l->head;
        list_remove(l, j);
        job_free(j);
    }
}

/** suelta una referencia; el último libera el pool. Sin el mutex tomado */
static void
pool_release(struct pool *p) {
    pthread_mutex_lock(&p->mutex);
    const unsigned remaining = --p->refs;
    pthread_mutex_unlock(&p->mutex);
    if(remaining == 0) {
        pthread_cond_destroy(&p->work);
        pthread_mutex_destroy(&p->mutex);
        free(p->workers);
        free(p);
    }
}

/* ---- hilos ---------------------------------------------------------------------- */

static void
pause_1ms(void) {
    nanosleep(&(struct timespec) { .tv_sec = 0, .tv_nsec = 1000 * 1000 }, NULL);
}

/**
 * Publica el resultado y avisa al selector, con el mutex tomado (resolver.h: así
 * resolver_destroy() garantiza que al retornar nadie más notifica). Lo devuelve tomado.
 */
static void
publish(struct pool *p, struct resolver_job *j, int error, struct addrinfo *result) {
    // Primero visible: el evento `block` puede atenderse apenas se notifica.
    j->error  = error;
    j->result = result;
    j->state  = JOB_DONE;
    list_push(&p->done, j);

    while(selector_notify_block(j->s, j->fd) == SELECTOR_ENOMEM) {
        // Si el aviso se pierde, la conexión queda retenida para siempre: se reintenta,
        // soltando el mutex para no frenar al resto mientras falta memoria.
        pthread_mutex_unlock(&p->mutex);
        pause_1ms();
        pthread_mutex_lock(&p->mutex);
        if(p->stopping) {
            // resolver_destroy() ya liberó el job (estaba en `done`) y no se notifica más.
            return;
        }
    }
}

static void *
worker_main(void *arg) {
    struct worker *w = arg;
    struct pool   *p = w->pool;
    const struct addrinfo hints = {
        .ai_family   = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP,
        // Sin AI_ADDRCONFIG: todas las familias, y connect.c prueba en orden (decisión 13).
        .ai_flags    = AI_NUMERICSERV,
    };

    pthread_mutex_lock(&p->mutex);
    for(;;) {
        while(!p->stopping && p->queue.head == NULL) {
            pthread_cond_wait(&p->work, &p->mutex);
        }
        if(p->stopping) {
            break;
        }
        struct resolver_job *j = p->queue.head;
        list_remove(&p->queue, j);
        p->queued--;
        j->state = JOB_RUNNING;
        w->busy  = true;
        pthread_mutex_unlock(&p->mutex);

        struct addrinfo *result = NULL;
        const int error = getaddrinfo(j->host, j->service, &hints, &result);
        if(error != 0) {
            result = NULL;
        }

        pthread_mutex_lock(&p->mutex);
        w->busy = false;
        if(p->stopping) {
            // resolver_destroy() ya retornó o está por hacerlo: el job es de este hilo y
            // nadie lo espera.
            j->result = result;
            job_free(j);
            break;
        }
        publish(p, j, error, result);
        if(p->stopping) {
            break;
        }
    }
    pthread_mutex_unlock(&p->mutex);
    pool_release(p);
    return NULL;
}

/**
 * Detiene un pool: lo marca, libera los jobs que no son de ningún hilo, espera a los
 * hilos ociosos y suelta a los que están en getaddrinfo. Libera la referencia de quien
 * llama (resolver_init o resolver_destroy).
 */
static void
pool_stop(struct pool *p, unsigned started) {
    pthread_mutex_lock(&p->mutex);
    p->stopping = true;
    pthread_cond_broadcast(&p->work);
    list_free(&p->queue);
    p->queued = 0;
    list_free(&p->done);
    // Se decide con el mutex tomado; los join, sin él (un hilo que termina lo necesita).
    // Un hilo ocioso no puede pasar a ocupado: la cola ya está vacía y `stopping`, puesto.
    for(unsigned i = 0; i < started; i++) {
        p->workers[i].join = !p->workers[i].busy;
    }
    pthread_mutex_unlock(&p->mutex);

    // `p` sigue vivo: quien llama conserva su referencia hasta pool_release().
    for(unsigned i = 0; i < started; i++) {
        if(p->workers[i].join) {
            pthread_join(p->workers[i].thread, NULL);
        } else {
            // Dentro de getaddrinfo, que no se puede interrumpir (resolver.h).
            pthread_detach(p->workers[i].thread);
        }
    }
    pool_release(p);
}

/* ---- API ------------------------------------------------------------------------ */

bool
resolver_init(unsigned workers, unsigned queue_max) {
    if(current != NULL || workers == 0) {
        return false;
    }
    struct pool *p = calloc(1, sizeof(*p));
    if(p == NULL) {
        return false;
    }
    p->workers = calloc(workers, sizeof(*p->workers));
    if(p->workers == NULL
       || pthread_mutex_init(&p->mutex, NULL) != 0) {
        free(p->workers);
        free(p);
        return false;
    }
    if(pthread_cond_init(&p->work, NULL) != 0) {
        pthread_mutex_destroy(&p->mutex);
        free(p->workers);
        free(p);
        return false;
    }
    p->queue_max = queue_max;
    p->nworkers  = workers;
    p->refs      = 1;

    // Los hilos nacen con todas las señales bloqueadas: SIGTERM, SIGINT y la del selector
    // son del hilo principal. Se restaura la máscara pase lo que pase.
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    unsigned started = 0;
    for(; started < workers; started++) {
        struct worker *w = &p->workers[started];
        w->pool = p;
        pthread_mutex_lock(&p->mutex);
        p->refs++;
        pthread_mutex_unlock(&p->mutex);
        if(pthread_create(&w->thread, NULL, worker_main, w) != 0) {
            pthread_mutex_lock(&p->mutex);
            p->refs--;
            pthread_mutex_unlock(&p->mutex);
            break;
        }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);

    if(started < workers) {
        pool_stop(p, started);
        return false;
    }
    current = p;
    return true;
}

void
resolver_destroy(void) {
    struct pool *p = current;
    if(p == NULL) {
        return;
    }
    current = NULL;
    pool_stop(p, p->nworkers);
}

enum resolver_status
resolver_submit(fd_selector s, int fd, const char *host, uint16_t port,
                struct resolver_job **job) {
    *job = NULL;
    struct pool *p = current;
    if(p == NULL || host == NULL) {
        return RESOLVER_ERROR;
    }
    const size_t len = strlen(host);
    struct resolver_job *j = calloc(1, sizeof(*j) + len + 1);
    if(j == NULL) {
        return RESOLVER_ERROR;
    }
    j->pool  = p;
    j->state = JOB_QUEUED;
    j->s     = s;
    j->fd    = fd;
    memcpy(j->host, host, len + 1);
    // En decimal: AI_NUMERICSERV no consulta /etc/services.
    snprintf(j->service, sizeof(j->service), "%u", (unsigned)port);

    pthread_mutex_lock(&p->mutex);
    if(p->queued >= p->queue_max) {
        pthread_mutex_unlock(&p->mutex);
        free(j);
        return RESOLVER_FULL;
    }
    list_push(&p->queue, j);
    p->queued++;
    pthread_cond_signal(&p->work);
    pthread_mutex_unlock(&p->mutex);

    *job = j;
    return RESOLVER_OK;
}

int
resolver_take(struct resolver_job **job, struct addrinfo **result) {
    struct resolver_job *j = *job;
    *job    = NULL;
    *result = NULL;
    if(j == NULL) {
        return EAI_FAIL;
    }
    struct pool *p = j->pool;
    pthread_mutex_lock(&p->mutex);
    // Solo se llama al recibir el evento: el job ya está publicado (DONE).
    list_remove(&p->done, j);
    pthread_mutex_unlock(&p->mutex);

    const int error = j->error;
    *result   = j->result;
    j->result = NULL;
    free(j);
    return error;
}

bool
resolver_cancel(struct resolver_job **job) {
    struct resolver_job *j = *job;
    if(j == NULL) {
        return true;
    }
    struct pool *p = j->pool;
    pthread_mutex_lock(&p->mutex);
    const bool queued = j->state == JOB_QUEUED;
    if(queued) {
        list_remove(&p->queue, j);
        p->queued--;
    }
    pthread_mutex_unlock(&p->mutex);
    if(!queued) {
        return false;
    }
    free(j);
    *job = NULL;
    return true;
}
