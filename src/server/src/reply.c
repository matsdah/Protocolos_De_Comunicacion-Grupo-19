/**
 * reply.c - respuesta al pedido y mapeo de errores. Dueño: Tony.
 */
#include "reply.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>

#include "addr.h"

/**
 * Respuesta al pedido, RFC 1928 §6:
 *
 *     +----+-----+-------+------+----------+----------+
 *     |VER | REP |  RSV  | ATYP | BND.ADDR | BND.PORT |
 *     +----+-----+-------+------+----------+----------+
 *     | 1  |  1  | X'00' |  1   | Variable |    2     |
 *     +----+-----+-------+------+----------+----------+
 *
 * El mapeo de errores sigue la decisión 14. Lo que esa decisión no nombra se
 * responde 0x01 (R-08). Ninguna de estas funciones devuelve 0x00: se usan solo
 * cuando hubo un error.
 */

/** VER REP RSV ATYP + dirección + puerto */
#define REPLY_IPV4_LEN (4 + 4 + 2)
#define REPLY_IPV6_LEN (4 + 16 + 2)

enum socks_reply
reply_from_errno(int err) {
    switch(err) {
        case ECONNREFUSED:
        case ECONNRESET:
            return SOCKS_REPLY_CONNECTION_REFUSED;
        case ENETUNREACH:
            return SOCKS_REPLY_NETWORK_UNREACHABLE;
        case EHOSTUNREACH:
            return SOCKS_REPLY_HOST_UNREACHABLE;
        case ETIMEDOUT:
            return SOCKS_REPLY_TTL_EXPIRED;
        case EAFNOSUPPORT:
            return SOCKS_REPLY_ATYP_NOT_SUPPORTED;
        case EMFILE:
        case ENFILE:
        case ENOMEM:
        case ENOBUFS:
            // falta de memoria o de descriptores
            return SOCKS_REPLY_GENERAL_FAILURE;
        default:
            return SOCKS_REPLY_GENERAL_FAILURE;
    }
}

enum socks_reply
reply_from_gai(int err) {
    switch(err) {
        case EAI_NONAME:
            // el nombre no existe
            return SOCKS_REPLY_HOST_UNREACHABLE;
        case EAI_FAMILY:
            return SOCKS_REPLY_ATYP_NOT_SUPPORTED;
        case EAI_AGAIN:
        case EAI_MEMORY:
        case EAI_SYSTEM:
            // falla temporal del DNS, falta de memoria o error del sistema
            return SOCKS_REPLY_GENERAL_FAILURE;
        default:
            // incluye EAI_NODATA y EAI_ADDRFAMILY, que con _POSIX_C_SOURCE no están
            // definidos (R-08)
            return SOCKS_REPLY_GENERAL_FAILURE;
    }
}

bool
reply_marshall(buffer *b, enum socks_reply code, const struct sockaddr *bound) {
    // Las IPv4 mapeadas (::ffff:a.b.c.d) se informan como IPv4. Sin dirección, o
    // con una familia que no es IP, se informa 0.0.0.0:0, como ante un error.
    struct sockaddr_storage ss;
    sa_family_t family = AF_UNSPEC;
    if(bound != NULL && addr_normalize(bound, &ss) != 0) {
        family = ss.ss_family;
    }

    const size_t len = family == AF_INET6 ? REPLY_IPV6_LEN : REPLY_IPV4_LEN;
    size_t room;
    uint8_t *ptr = buffer_write_ptr(b, &room);
    if(room < len) {
        return false;
    }

    ptr[0] = SOCKS_VERSION;
    ptr[1] = (uint8_t)code;
    ptr[2] = 0x00;
    if(family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)&ss;
        ptr[3] = SOCKS_ATYP_IPV6;
        memcpy(ptr + 4, &in6->sin6_addr, 16);
        // sin6_port ya está en orden de red, que es el que pide el RFC
        memcpy(ptr + 4 + 16, &in6->sin6_port, 2);
    } else if(family == AF_INET) {
        const struct sockaddr_in *in4 = (const struct sockaddr_in *)&ss;
        ptr[3] = SOCKS_ATYP_IPV4;
        memcpy(ptr + 4, &in4->sin_addr, 4);
        memcpy(ptr + 4 + 4, &in4->sin_port, 2);
    } else {
        ptr[3] = SOCKS_ATYP_IPV4;
        memset(ptr + 4, 0, 4 + 2);
    }
    buffer_write_adv(b, (ssize_t)len);
    return true;
}
