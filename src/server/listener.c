/**
 * listener.c - sockets pasivos. Dueño: Santi.
 */
#include "listener.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "selector.h"

static int
open_one(const struct addrinfo *ai, struct sockaddr_storage *bound) {
    const int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if(fd == -1) {
        return -1;
    }

    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){ 1 }, sizeof(int));
    // Se fija siempre: el valor por defecto depende del sistema.
    if(ai->ai_family == AF_INET6
       && setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &(int){ 0 }, sizeof(int)) == -1) {
        goto fail;
    }
    if(bind(fd, ai->ai_addr, ai->ai_addrlen) == -1
       || listen(fd, SOMAXCONN) == -1
       || selector_fd_set_nio(fd) == -1) {
        goto fail;
    }
    if(bound != NULL) {
        socklen_t len = sizeof(*bound);
        if(getsockname(fd, (struct sockaddr *)bound, &len) == -1) {
            goto fail;
        }
    }
    return fd;

fail:;
    const int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int
listener_open(const char *addr, unsigned short port, struct sockaddr_storage *bound) {
    const struct addrinfo hints = {
        .ai_family   = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP,
        // Solo literales: no bloquea consultando DNS.
        .ai_flags    = AI_PASSIVE | AI_NUMERICHOST | AI_NUMERICSERV,
    };
    char service[sizeof("65535")];
    snprintf(service, sizeof(service), "%hu", port);

    struct addrinfo *list;
    if(getaddrinfo(addr, service, &hints, &list) != 0) {
        errno = EINVAL;
        return -1;
    }
    const int fd = open_one(list, bound);
    freeaddrinfo(list);

    if(fd == -1 && strcmp(addr, "::") == 0
       && (errno == EAFNOSUPPORT || errno == EADDRNOTAVAIL)) {
        return listener_open("0.0.0.0", port, bound);
    }
    return fd;
}
