/**
 * auth.c - subnegociación usuario/contraseña (RFC 1929). Dueño: Tony.
 */
#include "auth.h"

/**
 * Subnegociación usuario/contraseña de RFC 1929 §2:
 *
 *     +----+------+----------+------+----------+
 *     |VER | ULEN |  UNAME   | PLEN |  PASSWD  |
 *     +----+------+----------+------+----------+
 *     | 1  |  1   | 1 to 255 |  1   | 1 to 255 |
 *     +----+------+----------+------+----------+
 *
 * y la respuesta:
 *
 *     +----+--------+
 *     |VER | STATUS |
 *     +----+--------+
 *     | 1  |   1    |
 *     +----+--------+
 *
 * VER es la versión de la subnegociación (0x01), no la de SOCKS. Se lee de a un byte
 * para poder cortar en cualquier punto y no consumir nada del mensaje siguiente.
 */

/** estados internos. El primero debe ser 0: auth_parser_init deja todo en cero */
enum auth_state {
    AUTH_ST_VERSION = 0,
    AUTH_ST_ULEN,
    AUTH_ST_UNAME,
    AUTH_ST_PLEN,
    AUTH_ST_PASSWD,
    AUTH_ST_DONE,
    AUTH_ST_ERROR,
};

/** RFC 1929: 0x00 es éxito; cualquier otro valor, falla */
#define AUTH_STATUS_SUCCESS 0x00
#define AUTH_STATUS_FAILURE 0x01

void
auth_parser_init(struct auth_parser *p) {
    *p = (struct auth_parser) { 0 };
}

static void
auth_parser_feed(struct auth_parser *p, const uint8_t c) {
    switch(p->state) {
        case AUTH_ST_VERSION:
            p->state = c == SOCKS_AUTH_VERSION ? AUTH_ST_ULEN : AUTH_ST_ERROR;
            break;
        case AUTH_ST_ULEN:
            // RFC 1929: UNAME ocupa de 1 a 255 bytes (auth.h: cero es error)
            p->ulen  = c;
            p->read  = 0;
            p->state = c == 0 ? AUTH_ST_ERROR : AUTH_ST_UNAME;
            break;
        case AUTH_ST_UNAME:
            // Se copia cualquier byte, incluido el cero: users_check compara con el
            // largo (users.h). El terminador es solo una comodidad.
            p->username[p->read++] = (char)c;
            if(p->read == p->ulen) {
                p->username[p->ulen] = '\0';
                p->state = AUTH_ST_PLEN;
            }
            break;
        case AUTH_ST_PLEN:
            p->plen  = c;
            p->read  = 0;
            p->state = c == 0 ? AUTH_ST_ERROR : AUTH_ST_PASSWD;
            break;
        case AUTH_ST_PASSWD:
            p->password[p->read++] = (char)c;
            if(p->read == p->plen) {
                p->password[p->plen] = '\0';
                p->state = AUTH_ST_DONE;
            }
            break;
        default:
            // estado corrupto: no se sigue leyendo
            p->state = AUTH_ST_ERROR;
            break;
    }
}

enum parse_status
auth_parser_consume(struct auth_parser *p, buffer *b) {
    // Al terminar (bien o mal) no se consume nada más: lo que quede en el buffer
    // es del estado siguiente.
    while(p->state != AUTH_ST_DONE && p->state != AUTH_ST_ERROR && buffer_can_read(b)) {
        auth_parser_feed(p, buffer_read(b));
    }

    switch(p->state) {
        case AUTH_ST_DONE:
            return PARSE_DONE;
        case AUTH_ST_ERROR:
            return PARSE_ERROR;
        default:
            return PARSE_MORE;
    }
}

bool
auth_marshall(buffer *b, bool success) {
    size_t n;
    uint8_t *ptr = buffer_write_ptr(b, &n);
    if(n < 2) {
        return false;
    }
    ptr[0] = SOCKS_AUTH_VERSION;
    ptr[1] = success ? AUTH_STATUS_SUCCESS : AUTH_STATUS_FAILURE;
    buffer_write_adv(b, 2);
    return true;
}
