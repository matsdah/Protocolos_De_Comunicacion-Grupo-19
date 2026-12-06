/**
 * mng_conn.c - conexión y lectura por líneas del cliente. Dueño: Mats.
 */
#include "mng_conn.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mng_proto.h"

int
mng_conn_connect(const char *host, unsigned short port) {
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM };
    struct addrinfo *res = NULL;
    char service[8];
    snprintf(service, sizeof(service), "%u", (unsigned)port);

    const int gai = getaddrinfo(host, service, &hints, &res);
    if(gai != 0) {
        fprintf(stderr, "%s: %s\n", host, gai_strerror(gai));
        return -1;
    }
    int fd = -1, err = 0;
    for(struct addrinfo *ai = res; ai != NULL && fd == -1; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if(fd == -1) {
            err = errno;
            continue;
        }
        if(connect(fd, ai->ai_addr, ai->ai_addrlen) == -1) {
            err = errno;
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if(fd == -1) {
        fprintf(stderr, "no se pudo conectar a %s:%u: %s\n", host, (unsigned)port, strerror(err));
    }
    return fd;
}

bool
mng_conn_send_line(int fd, const char *line) {
    char buf[MNG_LINE_MAX + 2];
    const int n = snprintf(buf, sizeof(buf), "%s" MNG_EOL, line);
    if(n < 0 || (size_t)n >= sizeof(buf)) {
        return false;
    }
    size_t sent = 0;
    while(sent < (size_t)n) {
        const ssize_t w = send(fd, buf + sent, (size_t)n - sent, MSG_NOSIGNAL);
        if(w < 0) {
            if(errno == EINTR) {
                continue;
            }
            return false;
        }
        sent += (size_t)w;
    }
    return true;
}

ssize_t
mng_conn_fill(struct mng_conn_reader *r, int fd) {
    if(r->len == sizeof(r->buf)) {
        // Lleno sin fin de línea: se descarta lo acumulado y la línea sigue descartándose.
        r->len        = 0;
        r->discarding = true;
    }
    ssize_t n;
    do {
        n = read(fd, r->buf + r->len, sizeof(r->buf) - r->len);
    } while(n < 0 && errno == EINTR);
    if(n > 0) {
        r->len += (size_t)n;
    }
    return n;
}

enum mng_conn_line
mng_conn_next(struct mng_conn_reader *r, char *out, size_t cap) {
    char *nl = memchr(r->buf, '\n', r->len);
    if(nl == NULL) {
        return MNG_CONN_NONE;
    }
    const size_t consumed = (size_t)(nl - r->buf) + 1;
    size_t len = consumed - 1;
    if(len > 0 && r->buf[len - 1] == '\r') {
        len--;
    }
    enum mng_conn_line ret = MNG_CONN_LINE;
    if(r->discarding) {
        // Es el final de una línea que no entró en el buffer.
        r->discarding = false;
        ret = MNG_CONN_TOO_LONG;
    } else if(len >= cap) {
        ret = MNG_CONN_TOO_LONG;
    } else {
        memcpy(out, r->buf, len);
        out[len] = '\0';
    }
    memmove(r->buf, r->buf + consumed, r->len - consumed);
    r->len -= consumed;
    return ret;
}
