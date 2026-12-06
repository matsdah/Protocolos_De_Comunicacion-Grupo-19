#ifndef HELLO_H
#define HELLO_H

#include <stdbool.h>
#include <stdint.h>

#include "buffer.h"
#include "parse.h"
#include "socks5.h"

/**
 * hello.h - saludo: VER NMETHODS METHODS (RFC 1928 §3). Dueño: Tony.
 *
 * No hace E/S ni conoce la conexión: se prueba con un buffer.
 */
struct hello_parser {
    /** estado interno */
    unsigned state;
    /** métodos que faltan leer */
    uint8_t  remaining;
    /** métodos que ofreció el cliente */
    bool     offers_no_auth;
    bool     offers_userpass;
};

void hello_parser_init(struct hello_parser *p);

/**
 * Consume de `b` hasta completar el mensaje y ni un byte más. Puede llamarse con
 * el mensaje partido en cualquier punto.
 */
enum parse_status hello_parser_consume(struct hello_parser *p, buffer *b);

/**
 * Elige el método (decisión 3). Prefiere usuario y contraseña aunque se permita
 * no autenticarse, para conservar la identidad en el registro.
 */
enum socks_method hello_select_method(const struct hello_parser *p, bool allow_no_auth);

/** escribe VER METHOD. Retorna false si no hay lugar (no escribe nada) */
bool hello_marshall(buffer *b, enum socks_method method);

#endif
