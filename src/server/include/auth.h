#ifndef AUTH_H
#define AUTH_H

#include <stdbool.h>
#include <stdint.h>

#include "buffer.h"
#include "parse.h"
#include "socks5.h"

/**
 * auth.h - subnegociación usuario/contraseña (RFC 1929). Dueño: Tony.
 *
 * No hace E/S ni valida credenciales: de eso se encarga handshake.c con users.h.
 */
struct auth_parser {
    /** estado interno */
    unsigned state;
    uint8_t  read;

    /**
     * Terminados en cero por comodidad, pero el largo válido es ulen y plen: el
     * RFC permite cualquier byte, incluido el cero.
     */
    uint8_t  ulen;
    uint8_t  plen;
    char     username[SOCKS_STR_MAX + 1];
    char     password[SOCKS_STR_MAX + 1];
};

void auth_parser_init(struct auth_parser *p);

/** mismas reglas que hello_parser_consume. ULEN o PLEN en cero es PARSE_ERROR */
enum parse_status auth_parser_consume(struct auth_parser *p, buffer *b);

/** escribe VER STATUS. Retorna false si no hay lugar (no escribe nada) */
bool auth_marshall(buffer *b, bool success);

#endif
