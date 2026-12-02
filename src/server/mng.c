#include "mng.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clock.h"
#include "config.h"
#include "mng_cmd.h"
#include "mng_proto.h"

/*
 * Toda la E/S de las sesiones de administración. La interpretación de cada línea
 * es de mng_cmd.c. Protocolo: docs/protocolo-mng.txt.
 *
 * Una sesión atiende un comando por vez: mientras tiene una respuesta sin enviar no
 * lee ni interpreta más (protocolo §2.4). Así la memoria por sesión queda acotada
 * aunque el cliente mande comandos sin leer las respuestas.
 */

/** plazo para autenticarse, desde el saludo (protocolo §6) */
#define AUTH_TIMEOUT_MS (30 * 1000)
/** inactividad permitida ya autenticado (protocolo §6) */
#define IDLE_TIMEOUT_MS (10 * 60 * 1000)

/** largo máximo de las credenciales del administrador */
#define ADMIN_STR_MAX 255

struct session {
    bool                   used;
    int                    fd;
    struct mng_cmd_session cmd;

    /** bytes recibidos que todavía no forman una línea completa, o líneas en espera */
    char                   in[MNG_LINE_MAX];
    size_t                 in_len;
    /** se está descartando una línea demasiado larga, hasta su '\n' */
    bool                   discarding;
    /** el cliente cerró su escritura */
    bool                   eof;

    struct mng_cmd_out     out;
    /** cerrar en cuanto se envíe lo pendiente */
    bool                   closing;
    int64_t                deadline;
};

static struct session sessions[CONFIG_MNG_SESSIONS_MAX];
static fd_selector    selector;
static int            listener = -1;
static char           admin_user[ADMIN_STR_MAX + 1];
static char           admin_pass[ADMIN_STR_MAX + 1];

static void session_close(struct session *s);

/* ---- Credenciales ---------------------------------------------------------- */

/** 1 a 255 bytes entre 0x21 y 0x7E: no puede tener espacios, que separan argumentos */
static bool
valid_credential(const char *s) {
    if(s == NULL) {
        return false;
    }
    const size_t len = strlen(s);
    if(len == 0 || len > ADMIN_STR_MAX) {
        return false;
    }
    for(size_t i = 0; i < len; i++) {
        if((unsigned char)s[i] < 0x21 || (unsigned char)s[i] > 0x7E) {
            return false;
        }
    }
    return true;
}

static bool
load_credentials(void) {
    const char *user = getenv(MNG_ENV_USER);
    const char *pass = getenv(MNG_ENV_PASS);
    if(user == NULL || pass == NULL) {
        fprintf(stderr, "administración: faltan las variables de entorno %s y %s\n",
                MNG_ENV_USER, MNG_ENV_PASS);
        return false;
    }
    if(!valid_credential(user) || !valid_credential(pass)) {
        fprintf(stderr, "administración: %s y %s deben tener de 1 a %d caracteres "
                "imprimibles, sin espacios\n", MNG_ENV_USER, MNG_ENV_PASS, ADMIN_STR_MAX);
        return false;
    }
    strcpy(admin_user, user);
    strcpy(admin_pass, pass);
    return true;
}

/* ---- Sesiones -------------------------------------------------------------- */

static bool
would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

/**
 * Interpreta las líneas completas del buffer de entrada, una por vez: se detiene
 * en cuanto hay una respuesta pendiente. Se llama al recibir y también al terminar
 * de enviar, porque pueden haber quedado líneas en el buffer (bytes sobrantes).
 */
static void
session_process(struct session *s) {
    while(!s->closing && s->out.len == 0) {
        char *nl = memchr(s->in, '\n', s->in_len);

        if(s->discarding) {
            if(nl == NULL) {
                s->in_len = 0;
                return;
            }
            const size_t drop = (size_t)(nl - s->in) + 1;
            memmove(s->in, s->in + drop, s->in_len - drop);
            s->in_len -= drop;
            s->discarding = false;
            mng_cmd_error(&s->out, MNG_E_LINE_TOO_LONG, "la linea supera los 1024 bytes");
            continue;
        }
        if(nl == NULL) {
            if(s->in_len == sizeof(s->in)) {
                // Lleno y sin fin de línea: la línea supera el máximo.
                s->discarding = true;
                s->in_len     = 0;
            }
            return;
        }

        const size_t consumed = (size_t)(nl - s->in) + 1;
        size_t len = consumed - 1;
        if(len > 0 && s->in[len - 1] == '\r') {
            len--;
        }
        const enum mng_cmd_result r = mng_cmd_execute(&s->cmd, s->in, len, &s->out);
        memmove(s->in, s->in + consumed, s->in_len - consumed);
        s->in_len -= consumed;

        if(r == MNG_CMD_CLOSE) {
            s->closing = true;
        }
        // El plazo de autenticación no se renueva; la inactividad sí, con cada comando.
        if(s->cmd.state == MNG_CMD_TRANSACTION) {
            s->deadline = clock_now_ms() + IDLE_TIMEOUT_MS;
        }
    }
}

/**
 * Fija el interés según el estado, o cierra. Puede liberar la sesión: quien la
 * llama no debe usar `s` después.
 */
static void
session_update(struct session *s) {
    if(s->out.len > 0) {
        selector_set_interest(selector, s->fd, OP_WRITE);
    } else if(s->closing || s->eof) {
        // Con eof, session_process ya respondió todas las líneas completas.
        session_close(s);
    } else {
        selector_set_interest(selector, s->fd, OP_READ);
    }
}

static void
session_read(struct selector_key *key) {
    struct session *s = key->data;
    const size_t space = sizeof(s->in) - s->in_len;

    const ssize_t n = recv(s->fd, s->in + s->in_len, space, 0);
    if(n == 0) {
        s->eof = true;
    } else if(n < 0) {
        if(would_block()) {
            return;
        }
        session_close(s);
        return;
    } else {
        s->in_len += (size_t)n;
    }
    session_process(s);
    session_update(s);
}

static void
session_write(struct selector_key *key) {
    struct session *s = key->data;

    const ssize_t n = send(s->fd, s->out.data, s->out.len, MSG_NOSIGNAL);
    if(n < 0) {
        if(would_block()) {
            return;
        }
        session_close(s);
        return;
    }
    mng_cmd_out_consume(&s->out, (size_t)n);
    if(s->out.len == 0) {
        session_process(s);
    }
    session_update(s);
}

/** el selector desregistró el fd: se libera la sesión */
static void
session_on_close(struct selector_key *key) {
    struct session *s = key->data;
    mng_cmd_out_free(&s->out);
    close(s->fd);
    s->used = false;
    s->fd   = -1;
}

static const struct fd_handler session_handler = {
    .handle_read  = session_read,
    .handle_write = session_write,
    .handle_close = session_on_close,
};

/** desregistra el fd; session_on_close libera. No usar `s` después */
static void
session_close(struct session *s) {
    selector_unregister_fd(selector, s->fd);
}

/** último aviso antes de cerrar (BUSY, TIMEOUT): un intento, sin bloquear */
static void
send_notice(int fd, const char *code, const char *text) {
    struct mng_cmd_out out = { 0 };
    mng_cmd_error(&out, code, text);
    if(!out.failed) {
        // Si no entra en el buffer del socket, se pierde: no vale la pena esperar.
        if(send(fd, out.data, out.len, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
            // nada que hacer: igual se cierra
        }
    }
    mng_cmd_out_free(&out);
}

static int
set_nonblocking(int fd) {
    // No se usa selector_fd_set_nio: lee las flags con F_GETFD (decisiones.md §7).
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags == -1 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static struct session *
free_session(void) {
    for(size_t i = 0; i < CONFIG_MNG_SESSIONS_MAX; i++) {
        if(!sessions[i].used) {
            return &sessions[i];
        }
    }
    return NULL;
}

static void
passive_accept(struct selector_key *key) {
    const int fd = accept(key->fd, NULL, NULL);
    if(fd == -1) {
        // EAGAIN, EINTR, o el cliente se fue antes del accept: nada que hacer.
        return;
    }
    struct session *s = free_session();
    if(s == NULL) {
        send_notice(fd, MNG_E_BUSY, "se alcanzo el maximo de sesiones");
        close(fd);
        return;
    }
    if(set_nonblocking(fd) == -1) {
        close(fd);
        return;
    }

    *s = (struct session) {
        .used     = true,
        .fd       = fd,
        .deadline = clock_now_ms() + AUTH_TIMEOUT_MS,
    };
    mng_cmd_session_init(&s->cmd, admin_user, admin_pass);
    mng_cmd_greeting(&s->out);

    if(s->out.failed
       || selector_register(key->s, fd, &session_handler, OP_WRITE, s) != SELECTOR_SUCCESS) {
        mng_cmd_out_free(&s->out);
        close(fd);
        *s = (struct session) { .used = false, .fd = -1 };
    }
}

static const struct fd_handler passive_handler = {
    .handle_read = passive_accept,
};

/* ---- API ------------------------------------------------------------------- */

bool
mng_init(fd_selector s, int listener_fd) {
    if(!load_credentials()) {
        return false;
    }
    for(size_t i = 0; i < CONFIG_MNG_SESSIONS_MAX; i++) {
        sessions[i] = (struct session) { .used = false, .fd = -1 };
    }
    if(selector_register(s, listener_fd, &passive_handler, OP_READ, NULL) != SELECTOR_SUCCESS) {
        fprintf(stderr, "administración: no se pudo registrar el socket pasivo\n");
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
    for(size_t i = 0; i < CONFIG_MNG_SESSIONS_MAX; i++) {
        struct session *s = &sessions[i];
        if(s->used && now_ms >= s->deadline) {
            // Con una respuesta a medio enviar, el aviso quedaría en el medio de ella.
            if(s->out.len == 0) {
                send_notice(s->fd, MNG_E_TIMEOUT, "se vencio el plazo");
            }
            session_close(s);
        }
    }
}

void
mng_destroy(void) {
    for(size_t i = 0; i < CONFIG_MNG_SESSIONS_MAX; i++) {
        if(sessions[i].used) {
            session_close(&sessions[i]);
        }
    }
}
