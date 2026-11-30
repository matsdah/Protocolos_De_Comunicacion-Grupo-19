#ifndef REQUEST_H
#define REQUEST_H

#include <netinet/in.h>
#include <stdint.h>

#include "buffer.h"
#include "parse.h"
#include "socks5.h"

/**
 * request.h - pedido: VER CMD RSV ATYP DST.ADDR DST.PORT (RFC 1928 §4). Dueño: Tony.
 */

/** pedido ya interpretado. Vive en la conexión hasta el final: lo usa el registro */
struct socks_request {
    enum socks_cmd  cmd;
    enum socks_atyp atyp;
    union {
        struct in_addr  ipv4;
        struct in6_addr ipv6;
        /** terminado en cero; nunca está vacío ni tiene ceros en el medio */
        char            fqdn[SOCKS_STR_MAX + 1];
    } addr;
    /** en orden de host */
    uint16_t port;
};

struct request_parser {
    /** estado interno */
    unsigned state;
    uint8_t  addr_len;
    uint8_t  read;
    uint8_t  raw_port[2];
    /** dónde deja el resultado */
    struct socks_request *out;
    /** con PARSE_ERROR, qué responder al cliente */
    enum socks_reply error;
};

void request_parser_init(struct request_parser *p, struct socks_request *out);

/**
 * Mismas reglas que hello_parser_consume. Ante PARSE_ERROR deja en `error`:
 *   - ATYP desconocido                             -> 0x08
 *   - versión inválida, FQDN vacío o con un cero   -> 0x01
 *
 * Un CMD que no sea CONNECT no es error de parseo: lo rechaza handshake.c (0x07),
 * para responder después de haber leído el pedido completo.
 */
enum parse_status request_parser_consume(struct request_parser *p, buffer *b);

#endif
