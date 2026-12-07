/**
 * mng_conn.c - transporte del cliente de administración. Dueño: Mats.
 */
#include "mng_conn.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int64_t mng_conn_now_ms(void){
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool mng_conn_expired(const struct mng_conn *c){
    return mng_conn_now_ms() >= c->deadline;
}

/** espera `events` en el socket hasta el vencimiento de la sesión */
static enum mng_conn_status wait_for(struct mng_conn *c, short events){
    for(;;){
        const int64_t left = c->deadline - mng_conn_now_ms();
        if(left <= 0){
            return MNG_CONN_TIMEOUT;
        }
        struct pollfd p = { .fd = c->fd, .events = events };
        const int n = poll(&p, 1, left > 1000000 ? 1000000 : (int)left);
        if(n > 0){
            return MNG_CONN_OK;     // listo, o error o cierre: lo informa la operación
        }
        if(n < 0 && errno != EINTR){
            c->err = errno;
            return MNG_CONN_ERROR;
        }
    }
}

static enum mng_conn_status from_errno(struct mng_conn *c, int err){
    if(err == ECONNRESET || err == EPIPE){
        return MNG_CONN_CLOSED;
    }
    c->err = err;
    return MNG_CONN_ERROR;
}

enum mng_conn_status mng_conn_open(struct mng_conn *c, const char *addr, unsigned short port,
                                   int64_t deadline){
    *c = (struct mng_conn) { .fd = -1, .deadline = deadline };

    struct addrinfo hints = {
        .ai_family   = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_flags    = AI_NUMERICHOST | AI_NUMERICSERV,
    };
    struct addrinfo *res = NULL;
    char service[8];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    if(getaddrinfo(addr, service, &hints, &res) != 0){
        c->err = EINVAL;
        return MNG_CONN_ERROR;
    }
    c->fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if(c->fd == -1){
        c->err = errno;
        freeaddrinfo(res);
        return MNG_CONN_ERROR;
    }
    const int flags = fcntl(c->fd, F_GETFL, 0);
    if(flags == -1 || fcntl(c->fd, F_SETFL, flags | O_NONBLOCK) == -1){
        c->err = errno;
        freeaddrinfo(res);
        return MNG_CONN_ERROR;
    }
    const int r = connect(c->fd, res->ai_addr, res->ai_addrlen);
    const int connect_err = errno;
    freeaddrinfo(res);
    if(r == 0){
        // Conectó en el acto (puede pasar en loopback). El plazo se mira igual.
        return mng_conn_expired(c) ? MNG_CONN_TIMEOUT : MNG_CONN_OK;
    }
    if(connect_err != EINPROGRESS && connect_err != EINTR){
        c->err = connect_err;
        return MNG_CONN_ERROR;
    }
    const enum mng_conn_status st = wait_for(c, POLLOUT);
    if(st != MNG_CONN_OK){
        return st;
    }
    int so_error = 0;
    socklen_t len = sizeof(so_error);
    if(getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &so_error, &len) == -1){
        so_error = errno;
    }
    if(so_error != 0){
        c->err = so_error;
        return MNG_CONN_ERROR;
    }
    return mng_conn_expired(c) ? MNG_CONN_TIMEOUT : MNG_CONN_OK;
}

enum mng_conn_status mng_conn_send_line(struct mng_conn *c, const char *line){
    char buf[MNG_LINE_MAX + 1];
    const int n = snprintf(buf, sizeof(buf), "%s" MNG_EOL, line);
    if(n < 0 || n > MNG_LINE_MAX){
        c->err = EMSGSIZE;
        return MNG_CONN_ERROR;
    }
    size_t sent = 0;
    while(sent < (size_t)n){
        // Cada vuelta, aunque el envío anterior haya avanzado sin esperar.
        if(mng_conn_expired(c)){
            return MNG_CONN_TIMEOUT;
        }
        const ssize_t w = send(c->fd, buf + sent, (size_t)n - sent, MSG_NOSIGNAL);
        if(w > 0){
            sent += (size_t)w;
        }else if(w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)){
            const enum mng_conn_status st = wait_for(c, POLLOUT);
            if(st != MNG_CONN_OK){
                return st;
            }
        }else if(w < 0 && errno != EINTR){
            return from_errno(c, errno);
        }
    }
    return MNG_CONN_OK;
}

enum mng_conn_status mng_conn_read_line(struct mng_conn *c, char *out, size_t cap){
    for(;;){
        // Cada vuelta: una línea que ya estaba en el buffer no se entrega con el plazo vencido.
        if(mng_conn_expired(c)){
            return MNG_CONN_TIMEOUT;
        }
        char *nl = memchr(c->in, '\n', c->in_len);
        if(nl != NULL){
            const size_t consumed = (size_t)(nl - c->in) + 1;
            if(consumed < 2 || c->in[consumed - 2] != '\r'){
                return MNG_CONN_INVALID;        // LF solo: el servidor siempre manda CRLF
            }
            const size_t len = consumed - 2;
            for(size_t i = 0; i < len; i++){
                const unsigned char b = (unsigned char)c->in[i];
                if(b < 0x20 || b > 0x7E){
                    return MNG_CONN_INVALID;    // un NUL, un CR suelto u otro no imprimible
                }
            }
            if(len >= cap){
                return MNG_CONN_TOO_LONG;
            }
            memcpy(out, c->in, len);
            out[len] = '\0';
            memmove(c->in, c->in + consumed, c->in_len - consumed);
            c->in_len -= consumed;
            return MNG_CONN_OK;
        }
        if(c->in_len == sizeof(c->in)){
            return MNG_CONN_TOO_LONG;     // MNG_LINE_MAX bytes sin fin de línea
        }
        const ssize_t r = recv(c->fd, c->in + c->in_len, sizeof(c->in) - c->in_len, 0);
        if(r > 0){
            c->in_len += (size_t)r;
        }else if(r == 0){
            return MNG_CONN_CLOSED;
        }else if(errno == EAGAIN || errno == EWOULDBLOCK){
            const enum mng_conn_status st = wait_for(c, POLLIN);
            if(st != MNG_CONN_OK){
                return st;
            }
        }else if(errno != EINTR){
            return from_errno(c, errno);
        }
    }
}

void mng_conn_close(struct mng_conn *c){
    if(c->fd != -1){
        close(c->fd);
        c->fd = -1;
    }
}

const char *mng_conn_strerror(const struct mng_conn *c, enum mng_conn_status st){
    switch(st){
        case MNG_CONN_OK:       return "sin error";
        case MNG_CONN_TIMEOUT:  return "venció el plazo de la sesión";
        case MNG_CONN_CLOSED:   return "el servidor cerró la conexión";
        case MNG_CONN_TOO_LONG: return "el servidor envió una línea demasiado larga";
        case MNG_CONN_INVALID:  return "el servidor envió una línea mal formada";
        case MNG_CONN_ERROR:    return strerror(c->err);
    }
    return "error desconocido";
}
