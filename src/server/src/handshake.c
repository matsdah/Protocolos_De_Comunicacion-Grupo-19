/**
 * handshake.c - decisiones del handshake SOCKS. Dueño: Tony.
 */
#include "handshake.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>

#include "access_log.h"
#include "clock.h"
#include "config.h"
#include "conn.h"
#include "connect.h"
#include "metrics.h"
#include "reply.h"
#include "resolver.h"
#include "users.h"

/**
 * Decisiones del handshake (contratos.md §3-§4). conn.c hace toda la E/S: acá solo se
 * interpretan los buffers y se elige el estado siguiente.
 *
 * Solo funciones de handshake.h son públicas: conn_test.c las reemplaza por unas de
 * juguete y el enlazador no debe traer este objeto (todo lo demás es static).
 */

static void handshake_log(struct conn *c, enum access_event event){
    struct access_info info;
    conn_access_info(c, &info);
    access_log_write(event, &info);
}

/* ---- CONN_HELLO_READ / CONN_HELLO_WRITE --------------------------------------- */

void hello_read_init(struct conn *c){
    hello_parser_init(&c->parser.hello);
}

unsigned hello_read_process(struct conn *c){
    const enum parse_status st = hello_parser_consume(&c->parser.hello, &c->buf[DIR_C2O]);
    if(st == PARSE_MORE){
        return CONN_HELLO_READ;
    }
    if(st != PARSE_DONE){
        // VER distinto de 5: no es SOCKSv5 y no hay respuesta posible.
        return CONN_ERROR;
    }

    // allow_no_auth se lee ahora: un SET vale en el acto (config.h).
    c->method = hello_select_method(&c->parser.hello, config_get()->allow_no_auth);
    if(!hello_marshall(&c->buf[DIR_O2C], c->method)){
        // buf[DIR_O2C] está vacío y mide al menos CONFIG_BUFFER_MIN (contratos.md §6)
        return CONN_ERROR;
    }
    return CONN_HELLO_WRITE;
}

unsigned hello_write_done(struct conn *c){
    switch(c->method){
        case SOCKS_METHOD_USERPASS:
            return CONN_AUTH_READ;
        case SOCKS_METHOD_NO_AUTH:
            return CONN_REQUEST_READ;
        default:
            // 0xFF: no hay método aceptable; se cierra sin RST (decisión 22)
            return CONN_LINGER;
    }
}

/* ---- CONN_AUTH_READ / CONN_AUTH_WRITE ------------------------------------------ */

void auth_read_init(struct conn *c){
    auth_parser_init(&c->parser.auth);
}

unsigned auth_read_process(struct conn *c){
    struct auth_parser *p = &c->parser.auth;
    const enum parse_status st = auth_parser_consume(p, &c->buf[DIR_C2O]);
    if(st == PARSE_MORE){
        return CONN_AUTH_READ;
    }
    if(st != PARSE_DONE){
        // No es una subnegociación válida (VER, o un largo en cero): no hay credenciales que
        // validar ni que contar. Se cierra sin responder, como un saludo con otra versión.
        return CONN_ERROR;
    }

    // Con el largo: las credenciales llegan de la red y pueden tener bytes cero (users.h).
    c->authenticated = users_check(p->username, p->ulen, p->password, p->plen);
    // La contraseña no se guarda más de lo necesario.
    memset(p->password, 0, sizeof(p->password));
    p->plen = 0;
    // Copia para el registro de CONNECT y CLOSE: ahí el nombre ya pasó users_check y es
    // ASCII imprimible (decisión 18).
    memcpy(c->username, p->username, p->ulen);
    c->username[p->ulen] = '\0';

    if(!auth_marshall(&c->buf[DIR_O2C], c->authenticated)){
        // buf[DIR_O2C] está vacío y mide al menos CONFIG_BUFFER_MIN (contratos.md §6)
        return CONN_ERROR;
    }
    if(!c->authenticated){
        metrics_auth_failed();
        // El nombre del parser, con su largo: c->username se corta en el primer cero (R-29).
        struct access_info info;
        conn_access_info(c, &info);
        info.user     = p->username;
        info.user_len = p->ulen;
        access_log_write(ACCESS_AUTH_FAIL, &info);
    }
    return CONN_AUTH_WRITE;
}

unsigned auth_write_done(struct conn *c){
    // RFC 1929 §2: tras una falla, el servidor DEBE cerrar; sin RST (decisión 22).
    return c->authenticated ? CONN_REQUEST_READ : CONN_LINGER;
}

/* ---- CONN_REQUEST_READ -------------------------------------------------------- */

void request_read_init(struct conn *c){
    request_parser_init(&c->parser.request, &c->request);
    c->has_request = false;
}

/** destino pedido como IP literal, en un sockaddr. Retorna su largo */
static socklen_t handshake_literal(const struct socks_request *r, struct sockaddr_storage *ss){
    memset(ss, 0, sizeof(*ss));
    if(r->atyp == SOCKS_ATYP_IPV4){
        struct sockaddr_in *in = (struct sockaddr_in *)ss;
        in->sin_family = AF_INET;
        in->sin_port   = htons(r->port);
        in->sin_addr   = r->addr.ipv4;
        return sizeof(*in);
    }
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)ss;
    in6->sin6_family = AF_INET6;
    in6->sin6_port   = htons(r->port);
    in6->sin6_addr   = r->addr.ipv6;
    return sizeof(*in6);
}

unsigned request_read_process(struct conn *c){
    struct request_parser *p = &c->parser.request;
    const enum parse_status st = request_parser_consume(p, &c->buf[DIR_C2O]);
    if(st == PARSE_MORE){
        return CONN_REQUEST_READ;
    }
    if(st != PARSE_DONE){
        return handshake_fail(c, p->error);
    }
    c->has_request = true;

    // Se responde recién con el pedido completo leído (request.h).
    if(c->request.cmd != SOCKS_CMD_CONNECT){
        return handshake_fail(c, SOCKS_REPLY_CMD_NOT_SUPPORTED);
    }

    if(c->request.atyp == SOCKS_ATYP_FQDN){
        // Cola llena o pool sin iniciar: falla temporal (decisión 14).
        if(resolver_submit(c->selector, c->client_fd, c->request.addr.fqdn, c->request.port,
                           &c->dns_job) != RESOLVER_OK){
            return handshake_fail(c, SOCKS_REPLY_GENERAL_FAILURE);
        }
        return CONN_RESOLVING;
    }

    struct sockaddr_storage ss;
    const socklen_t len = handshake_literal(&c->request, &ss);
    connect_ctx_set_literal(&c->connect, (const struct sockaddr *)&ss, len);
    // connect_start se llama acá y no al llegar a CONN_CONNECTING: puede fallar
    // (contratos.md §4).
    return connect_start(c);
}

/* ---- CONN_RESOLVING ----------------------------------------------------------- */

unsigned resolve_done(struct conn *c){
    // El job se retira una sola vez (resolver.h, regla 4); deja dns_job en NULL.
    struct addrinfo *result = NULL;
    const int error = resolver_take(&c->dns_job, &result);
    // El aviso puede atenderse con el plazo ya vencido: cada vuelta atiende el selector antes
    // que conn_tick (main.c). Vencido es vencido: se responde como resolve_timeout y no se
    // intenta conectar (R-38).
    if(c->deadline != 0 && clock_now_ms() >= c->deadline){
        if(result != NULL){
            freeaddrinfo(result);
        }
        return resolve_timeout(c);
    }
    if(error != 0 || result == NULL){
        // Nombre inexistente 0x04; el resto, 0x01 (decisión 14, R-08).
        return handshake_fail(c, error != 0 ? reply_from_gai(error) : SOCKS_REPLY_GENERAL_FAILURE);
    }
    // La lista pasa a connect_ctx (la libera connect_ctx_destroy) antes de intentar: las
    // candidatas se prueban en el orden de getaddrinfo (decisión 13).
    connect_ctx_set_resolved(&c->connect, result);
    return connect_start(c);
}

unsigned resolve_timeout(struct conn *c){
    // El job puede seguir en vuelo: lo retira conn.c cuando llegue el aviso.
    return handshake_fail(c, SOCKS_REPLY_GENERAL_FAILURE);
}

/* ---- Respuesta al pedido ------------------------------------------------------ */

unsigned handshake_succeed(struct conn *c){
    // Precondición (connect.c): origin_fd ya está conectado al destino. BND.ADDR y
    // BND.PORT son su dirección local (RFC 1928 §6, decisión 14). Sin un origen o sin
    // una dirección IP real que informar no hay éxito que anunciar: 0x01, sin marcar
    // connected (R-15).
    struct sockaddr_storage bound;
    socklen_t len = sizeof(bound);
    if(c->origin_fd < 0
       || getsockname(c->origin_fd, (struct sockaddr *)&bound, &len) != 0
       || (bound.ss_family != AF_INET && bound.ss_family != AF_INET6)){
        return handshake_fail(c, SOCKS_REPLY_GENERAL_FAILURE);
    }

    if(!reply_marshall(&c->buf[DIR_O2C], SOCKS_REPLY_SUCCEEDED, (const struct sockaddr *)&bound)){
        return CONN_ERROR;
    }
    c->reply     = SOCKS_REPLY_SUCCEEDED;
    c->connected = true;
    metrics_reply(SOCKS_REPLY_SUCCEEDED);
    handshake_log(c, ACCESS_CONNECT);
    return CONN_REPLY_WRITE;
}

unsigned handshake_fail(struct conn *c, enum socks_reply code){
    // Solo responde errores. Un 0x00 o un código fuera del RFC sería un error de
    // programación: se responde 0x01, y además metrics_reply no se sale de su tabla.
    if(code == SOCKS_REPLY_SUCCEEDED || (unsigned)code >= SOCKS_REPLY_COUNT){
        code = SOCKS_REPLY_GENERAL_FAILURE;
    }
    if(!reply_marshall(&c->buf[DIR_O2C], code, NULL)){
        return CONN_ERROR;
    }
    c->reply = code;
    metrics_reply(code);
    handshake_log(c, ACCESS_REJECT);
    return CONN_REPLY_WRITE;
}

unsigned reply_write_done(struct conn *c){
    // `connected` solo lo marca handshake_succeed: no depende de que `reply` valga 0
    // por haber nacido en cero.
    return c->connected && c->reply == SOCKS_REPLY_SUCCEEDED ? CONN_COPY : CONN_LINGER;
}
