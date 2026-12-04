/**
 * request.c - pedido SOCKSv5 (RFC 1928 §4). Dueño: Tony.
 */
#include "request.h"

#include <string.h>

/**
 * Pedido de RFC 1928 §4:
 *
 *     +----+-----+-------+------+----------+----------+
 *     |VER | CMD |  RSV  | ATYP | DST.ADDR | DST.PORT |
 *     +----+-----+-------+------+----------+----------+
 *     | 1  |  1  | X'00' |  1   | Variable |    2     |
 *     +----+-----+-------+------+----------+----------+
 *
 * DST.ADDR mide 4 bytes (IPv4), 16 (IPv6) o 1 + n (FQDN: un byte de largo y n bytes,
 * sin terminador). DST.PORT viene en orden de red.
 *
 * Se lee de a un byte, igual que el saludo: se puede cortar en cualquier punto y no
 * se consume nada del mensaje siguiente.
 */

/** estados internos. El primero debe ser 0: request_parser_init deja todo en cero */
enum request_state {
    REQUEST_ST_VERSION = 0,
    REQUEST_ST_CMD,
    REQUEST_ST_RSV,
    REQUEST_ST_ATYP,
    REQUEST_ST_FQDN_LEN,
    REQUEST_ST_ADDR,
    REQUEST_ST_PORT,
    REQUEST_ST_DONE,
    REQUEST_ST_ERROR,
};

#define IPV4_LEN 4
#define IPV6_LEN 16

void
request_parser_init(struct request_parser *p, struct socks_request *out) {
    *p = (struct request_parser) {
        .out   = out,
        // Si algún camino de error olvidara fijarlo, se responde una falla y nunca
        // 0x00 (éxito), que es el valor cero del enum.
        .error = SOCKS_REPLY_GENERAL_FAILURE,
    };
    // Que no quede nada de un pedido anterior: `out` vive en la conexión.
    memset(out, 0, sizeof(*out));
}

static void
request_fail(struct request_parser *p, const enum socks_reply error) {
    p->error = error;
    p->state = REQUEST_ST_ERROR;
}

/** dónde se copia DST.ADDR según ATYP */
static uint8_t *
request_addr_dst(struct socks_request *out) {
    switch(out->atyp) {
        case SOCKS_ATYP_IPV4:
            return (uint8_t *)&out->addr.ipv4;
        case SOCKS_ATYP_IPV6:
            return (uint8_t *)&out->addr.ipv6;
        default:
            return (uint8_t *)out->addr.fqdn;
    }
}

static void
request_parser_feed(struct request_parser *p, const uint8_t c) {
    struct socks_request *out = p->out;

    switch(p->state) {
        case REQUEST_ST_VERSION:
            if(c == SOCKS_VERSION) {
                p->state = REQUEST_ST_CMD;
            } else {
                request_fail(p, SOCKS_REPLY_GENERAL_FAILURE);
            }
            break;
        case REQUEST_ST_CMD:
            // Cualquier valor: un CMD que no sea CONNECT lo rechaza handshake.c con
            // 0x07, después de leer el pedido completo (request.h).
            out->cmd = (enum socks_cmd)c;
            p->state = REQUEST_ST_RSV;
            break;
        case REQUEST_ST_RSV:
            // RFC 1928 §4: RSV es X'00'. Otro valor es un pedido mal formado (R-05).
            if(c == 0x00) {
                p->state = REQUEST_ST_ATYP;
            } else {
                request_fail(p, SOCKS_REPLY_GENERAL_FAILURE);
            }
            break;
        case REQUEST_ST_ATYP:
            out->atyp = (enum socks_atyp)c;
            p->read   = 0;
            switch(c) {
                case SOCKS_ATYP_IPV4:
                    p->addr_len = IPV4_LEN;
                    p->state    = REQUEST_ST_ADDR;
                    break;
                case SOCKS_ATYP_IPV6:
                    p->addr_len = IPV6_LEN;
                    p->state    = REQUEST_ST_ADDR;
                    break;
                case SOCKS_ATYP_FQDN:
                    p->state = REQUEST_ST_FQDN_LEN;
                    break;
                default:
                    // Sin ATYP no se sabe cuánto mide el resto: se responde enseguida.
                    request_fail(p, SOCKS_REPLY_ATYP_NOT_SUPPORTED);
                    break;
            }
            break;
        case REQUEST_ST_FQDN_LEN:
            if(c == 0) {
                request_fail(p, SOCKS_REPLY_GENERAL_FAILURE);
            } else {
                p->addr_len = c;
                p->state    = REQUEST_ST_ADDR;
            }
            break;
        case REQUEST_ST_ADDR:
            // Un cero en el nombre lo cortaría al usarlo como texto: getaddrinfo y el
            // registro verían otro nombre que el pedido.
            if(out->atyp == SOCKS_ATYP_FQDN && c == 0) {
                request_fail(p, SOCKS_REPLY_GENERAL_FAILURE);
                break;
            }
            request_addr_dst(out)[p->read++] = c;
            if(p->read == p->addr_len) {
                if(out->atyp == SOCKS_ATYP_FQDN) {
                    out->addr.fqdn[p->addr_len] = '\0';
                }
                p->read  = 0;
                p->state = REQUEST_ST_PORT;
            }
            break;
        case REQUEST_ST_PORT:
            p->raw_port[p->read++] = c;
            if(p->read == sizeof(p->raw_port)) {
                // orden de red (big endian) a orden de host
                out->port = (uint16_t)((p->raw_port[0] << 8) | p->raw_port[1]);
                p->state  = REQUEST_ST_DONE;
            }
            break;
        default:
            // estado corrupto: no se sigue leyendo
            request_fail(p, SOCKS_REPLY_GENERAL_FAILURE);
            break;
    }
}

enum parse_status
request_parser_consume(struct request_parser *p, buffer *b) {
    // Al terminar (bien o mal) no se consume nada más: lo que quede en el buffer es
    // del túnel (COPY) o se descarta en LINGER.
    while(p->state != REQUEST_ST_DONE && p->state != REQUEST_ST_ERROR && buffer_can_read(b)) {
        request_parser_feed(p, buffer_read(b));
    }

    switch(p->state) {
        case REQUEST_ST_DONE:
            return PARSE_DONE;
        case REQUEST_ST_ERROR:
            return PARSE_ERROR;
        default:
            return PARSE_MORE;
    }
}
