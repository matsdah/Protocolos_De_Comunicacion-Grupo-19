/**
 * hello.c - saludo SOCKSv5 (RFC 1928 §3). Dueño: Tony.
 */
#include "hello.h"

/**
 * Saludo de RFC 1928 §3:
 *
 *     +----+----------+----------+
 *     |VER | NMETHODS | METHODS  |
 *     +----+----------+----------+
 *     | 1  |    1     | 1 to 255 |
 *     +----+----------+----------+
 *
 * Se lee de a un byte para poder cortar en cualquier punto y no consumir nada del
 * mensaje siguiente.
 */

/** estados internos. El primero debe ser 0: hello_parser_init deja todo en cero */
enum hello_state {
    HELLO_ST_VERSION = 0,
    HELLO_ST_NMETHODS,
    HELLO_ST_METHODS,
    HELLO_ST_DONE,
    HELLO_ST_ERROR,
};

void hello_parser_init(struct hello_parser *p){
    *p = (struct hello_parser) { 0 };
}

static void hello_parser_feed(struct hello_parser *p, const uint8_t c){
    switch(p->state){
        case HELLO_ST_VERSION:
            p->state = c == SOCKS_VERSION ? HELLO_ST_NMETHODS : HELLO_ST_ERROR;
            break;
        case HELLO_ST_NMETHODS:
            // Sin métodos el saludo termina acá: como no ofreció ninguno, ninguno es
            // aceptable y se responde 0xFF, como microsocks y go-socks5 (R-03).
            if(c == 0){
                p->state = HELLO_ST_DONE;
            }else{
                p->remaining = c;
                p->state     = HELLO_ST_METHODS;
            }
            break;
        case HELLO_ST_METHODS:
            // Solo se anota qué ofreció: elegir recién al terminar la lista
            // (hello_select_method). Los métodos desconocidos se ignoran.
            if(c == SOCKS_METHOD_NO_AUTH){
                p->offers_no_auth = true;
            }else if(c == SOCKS_METHOD_USERPASS){
                p->offers_userpass = true;
            }
            p->remaining--;
            if(p->remaining == 0){
                p->state = HELLO_ST_DONE;
            }
            break;
        default:
            // estado corrupto: no se sigue leyendo
            p->state = HELLO_ST_ERROR;
            break;
    }
}

enum parse_status hello_parser_consume(struct hello_parser *p, buffer *b){
    // Al terminar (bien o mal) no se consume nada más: lo que quede en el buffer
    // es del estado siguiente.
    while(p->state != HELLO_ST_DONE && p->state != HELLO_ST_ERROR && buffer_can_read(b)){
        hello_parser_feed(p, buffer_read(b));
    }

    switch(p->state){
        case HELLO_ST_DONE:
            return PARSE_DONE;
        case HELLO_ST_ERROR:
            return PARSE_ERROR;
        default:
            return PARSE_MORE;
    }
}

enum socks_method hello_select_method(const struct hello_parser *p, bool allow_no_auth){
    // Decisión 3: si ofrece ambos se elige usuario y contraseña, para conservar
    // la identidad en el registro, aunque se permita no autenticarse.
    if(p->offers_userpass){
        return SOCKS_METHOD_USERPASS;
    }
    if(p->offers_no_auth && allow_no_auth){
        return SOCKS_METHOD_NO_AUTH;
    }
    return SOCKS_METHOD_NO_ACCEPTABLE;
}

bool hello_marshall(buffer *b, enum socks_method method){
    size_t n;
    uint8_t *ptr = buffer_write_ptr(b, &n);
    if(n < 2){
        return false;
    }
    ptr[0] = SOCKS_VERSION;
    ptr[1] = (uint8_t)method;
    buffer_write_adv(b, 2);
    return true;
}
