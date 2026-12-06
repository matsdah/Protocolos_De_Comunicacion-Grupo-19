#ifndef PARSE_H
#define PARSE_H

/**
 * parse.h - resultado común de los parsers del handshake. Dueño: Tony.
 */
enum parse_status {
    /** faltan bytes: volver a llamar cuando lleguen más */
    PARSE_MORE,
    /** mensaje completo. Los bytes que sobran quedan en el buffer */
    PARSE_DONE,
    /** mensaje inválido */
    PARSE_ERROR,
};

#endif
