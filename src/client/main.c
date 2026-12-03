/**
 * main.c - cliente de administración. Dueño: Mats.
 *
 * Se conecta, verifica el saludo y se autentica con las credenciales del entorno.
 * Después atiende a la vez la entrada estándar y el socket con poll(): cada línea
 * de la entrada es un comando, y cada respuesta se muestra sin el punto final de
 * las listas ni el dot-stuffing. Protocolo: docs/protocolo-mng.txt.
 *
 * El prompt aparece solo si la entrada es una terminal, así sirve para
 * automatizar: `./client < comandos.txt` (decisión 8).
 */
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "client_args.h"
#include "mng_conn.h"
#include "mng_proto.h"

/** códigos de salida */
#define EXIT_ERR_REPLY 1
#define EXIT_NO_SESSION 2

/** largo máximo de un comando, sin el CRLF */
#define CMD_MAX (MNG_LINE_MAX - 2)

/** comandos enviados sin respuesta todavía. Si se llena se deja de leer la entrada */
#define PENDING_MAX 256

enum reply_kind {
    /** una línea */
    REPLY_SIMPLE,
    /** +OK seguida de una lista terminada en "." */
    REPLY_LIST,
};

static struct {
    enum reply_kind kinds[PENDING_MAX];
    size_t          head;
    size_t          count;
} pending;

static void
pending_push(enum reply_kind k) {
    pending.kinds[(pending.head + pending.count) % PENDING_MAX] = k;
    pending.count++;
}

static void
pending_pop(void) {
    if(pending.count > 0) {
        pending.head = (pending.head + 1) % PENDING_MAX;
        pending.count--;
    }
}

/** primera palabra de `line`, para saber qué forma tiene la respuesta */
static enum reply_kind
classify(const char *line, bool *is_quit) {
    static const char *const lists[] = {
        MNG_CMD_METRICS, MNG_CMD_USERS, MNG_CMD_CONFIG, MNG_CMD_HELP,
    };
    char word[16];
    size_t n = 0;

    while(*line == ' ') {
        line++;
    }
    while(line[n] != ' ' && line[n] != '\0' && n < sizeof(word) - 1) {
        word[n] = line[n];
        n++;
    }
    word[n] = '\0';

    *is_quit = strcasecmp(word, MNG_CMD_QUIT) == 0;
    for(size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++) {
        if(strcasecmp(word, lists[i]) == 0) {
            return REPLY_LIST;
        }
    }
    return REPLY_SIMPLE;
}

static bool
blank(const char *line) {
    return line[strspn(line, " ")] == '\0';
}

static bool
starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/** lee una línea del servidor bloqueando. Retorna false si se cerró la conexión */
static bool
read_line(int fd, struct mng_conn_reader *r, char *line, size_t cap) {
    for(;;) {
        const enum mng_conn_line st = mng_conn_next(r, line, cap);
        if(st == MNG_CONN_LINE) {
            return true;
        }
        if(st == MNG_CONN_NONE && mng_conn_fill(r, fd) <= 0) {
            return false;
        }
    }
}

/** saludo y AUTH con la línea ya armada. Retorna false explicando el motivo por stderr */
static bool
open_session(int fd, struct mng_conn_reader *srv, const char *auth) {
    char line[MNG_LINE_MAX];

    if(!read_line(fd, srv, line, sizeof(line))) {
        fprintf(stderr, "el servidor cerró la conexión sin saludar\n");
        return false;
    }
    if(strcmp(line, MNG_OK " " MNG_GREETING_NAME " " MNG_PROTO_VERSION) != 0) {
        fprintf(stderr, starts_with(line, MNG_ERR) ? "el servidor rechazó la conexión: %s\n"
                                                   : "saludo inesperado: %s\n", line);
        return false;
    }

    if(!mng_conn_send_line(fd, auth) || !read_line(fd, srv, line, sizeof(line))) {
        fprintf(stderr, "se perdió la conexión al autenticarse\n");
        return false;
    }
    if(!starts_with(line, MNG_OK)) {
        fprintf(stderr, "autenticación rechazada: %s\n", line);
        return false;
    }
    return true;
}

/** estado de la sesión interactiva */
struct session {
    int                    fd;
    bool                   tty;
    struct mng_conn_reader srv;
    struct mng_conn_reader in;
    /** la entrada llegó a EOF (puede quedar una línea sin '\n' en el buffer) */
    bool                   in_eof;
    bool                   quit_sent;
    /** se está mostrando el cuerpo de una lista */
    bool                   in_list;
    unsigned               errors;
    bool                   prompt;
};

/** muestra una línea de respuesta y avanza la cola de pendientes */
static void
on_server_line(struct session *s, const char *line) {
    if(s->in_list) {
        if(strcmp(line, MNG_END) == 0) {
            s->in_list = false;
            pending_pop();
            s->prompt = true;
        } else {
            // dot-stuffing: una línea que empieza con "." llega con otro adelante
            puts(line[0] == '.' ? line + 1 : line);
        }
        return;
    }
    puts(line);
    if(starts_with(line, MNG_OK)) {
        if(pending.count > 0 && pending.kinds[pending.head] == REPLY_LIST) {
            s->in_list = true;
            return;
        }
    } else {
        s->errors++;
    }
    pending_pop();
    s->prompt = true;
}

/**
 * Envía las líneas completas de la entrada mientras haya lugar en la cola. Después
 * de QUIT no envía nada más: el servidor cierra y esos comandos no tendrían respuesta.
 */
static bool
send_input_lines(struct session *s) {
    char line[CMD_MAX + 1];

    while(!s->quit_sent && pending.count < PENDING_MAX) {
        const enum mng_conn_line st = mng_conn_next(&s->in, line, sizeof(line));
        if(st == MNG_CONN_NONE) {
            break;
        }
        if(st == MNG_CONN_TOO_LONG) {
            fprintf(stderr, "comando demasiado largo (máximo %d caracteres)\n", CMD_MAX);
            s->errors++;
            s->prompt = true;
            continue;
        }
        if(blank(line)) {
            s->prompt = true;
            continue;
        }
        bool is_quit;
        pending_push(classify(line, &is_quit));
        if(!mng_conn_send_line(s->fd, line)) {
            return false;
        }
        s->quit_sent |= is_quit;
    }
    // Con la entrada terminada y todo enviado, se cierra la sesión con QUIT.
    if(s->in_eof && s->in.len == 0 && !s->quit_sent && pending.count < PENDING_MAX) {
        pending_push(REPLY_SIMPLE);
        s->quit_sent = true;
        return mng_conn_send_line(s->fd, MNG_CMD_QUIT);
    }
    return true;
}

static void
read_input(struct session *s) {
    if(mng_conn_fill(&s->in, STDIN_FILENO) > 0) {
        return;
    }
    s->in_eof = true;
    if(s->in.len > 0) {
        // Una última línea sin '\n' también es un comando. Siempre hay lugar para el
        // '\n': mng_conn_fill vacía el buffer lleno antes de leer.
        s->in.buf[s->in.len++] = '\n';
    } else if(s->in.discarding) {
        // La entrada terminó en medio de una línea demasiado larga que ya se descartó
        // entera: no queda nada en el buffer que la reporte.
        s->in.discarding = false;
        fprintf(stderr, "comando demasiado largo (máximo %d caracteres)\n", CMD_MAX);
        s->errors++;
    }
}

/** atiende hasta que el servidor cierre. Retorna el código de salida */
static int
run(struct session *s) {
    char line[MNG_LINE_MAX];

    for(;;) {
        if(s->tty && s->prompt && !s->in_eof && !s->quit_sent && pending.count == 0) {
            fputs("> ", stdout);
            s->prompt = false;
        }
        fflush(stdout);

        const bool want_input = !s->in_eof && !s->quit_sent && pending.count < PENDING_MAX;
        struct pollfd fds[2] = {
            { .fd = s->fd, .events = POLLIN },
            { .fd = want_input ? STDIN_FILENO : -1, .events = POLLIN },
        };
        if(poll(fds, 2, -1) < 0) {
            continue;   // EINTR
        }

        if(fds[1].revents != 0) {
            read_input(s);
        }
        if(fds[0].revents != 0) {
            const bool open = mng_conn_fill(&s->srv, s->fd) > 0;
            enum mng_conn_line st;
            while((st = mng_conn_next(&s->srv, line, sizeof(line))) != MNG_CONN_NONE) {
                if(st == MNG_CONN_LINE) {
                    on_server_line(s, line);
                }
            }
            if(!open) {
                break;
            }
        }
        if(!send_input_lines(s)) {
            fprintf(stderr, "se perdió la conexión con el servidor\n");
            return EXIT_NO_SESSION;
        }
    }
    fflush(stdout);

    if(!s->quit_sent || pending.count > 0) {
        fprintf(stderr, "el servidor cerró la conexión\n");
        return EXIT_NO_SESSION;
    }
    // Interactivo no importa; redirigido, un -ERR debe poder detectarse.
    return s->errors > 0 && !s->tty ? EXIT_ERR_REPLY : EXIT_SUCCESS;
}

int
main(int argc, char **argv) {
    struct client_args args;
    client_args_parse(argc, argv, &args);

    // Las credenciales se revisan antes de conectarse: sin ellas no hay sesión posible.
    const char *user = getenv(MNG_ENV_USER);
    const char *pass = getenv(MNG_ENV_PASS);
    if(user == NULL || pass == NULL) {
        fprintf(stderr, "faltan las variables de entorno %s y %s\n", MNG_ENV_USER, MNG_ENV_PASS);
        return EXIT_NO_SESSION;
    }
    char auth[MNG_LINE_MAX];
    const int n = snprintf(auth, sizeof(auth), MNG_CMD_AUTH " %s %s", user, pass);
    if(n < 0 || n > CMD_MAX) {
        fprintf(stderr, "credenciales demasiado largas\n");
        return EXIT_NO_SESSION;
    }

    static struct session s;
    s.tty    = isatty(STDIN_FILENO);
    s.prompt = true;

    s.fd = mng_conn_connect(args.addr, args.port);
    if(s.fd == -1) {
        return EXIT_NO_SESSION;
    }
    if(!open_session(s.fd, &s.srv, auth)) {
        close(s.fd);
        return EXIT_NO_SESSION;
    }
    const int ret = run(&s);
    close(s.fd);
    return ret;
}
