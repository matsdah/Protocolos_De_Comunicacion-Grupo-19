#ifndef HANDSHAKE_H
#define HANDSHAKE_H

#include "socks5.h"

/**
 * handshake.h - decisiones del handshake SOCKS. Dueño: Tony.
 *
 * conn.c (Santi) hace toda la E/S y llama a estas funciones; ninguna lee ni escribe
 * sockets ni cambia intereses del selector. Así la E/S no bloqueante y las lecturas
 * y escrituras parciales se resuelven en un solo lugar.
 *
 * Contrato común de las que retornan `unsigned`: es el estado siguiente
 * (enum conn_state). Retornar el estado actual significa "faltan bytes".
 *
 * Leen de c->buf[DIR_C2O] y escriben respuestas en c->buf[DIR_O2C]. Ese buffer está
 * vacío al entrar, y su mínimo (CONFIG_BUFFER_MIN) alcanza para cualquier mensaje.
 */
struct conn;

/** CONN_HELLO_READ */
void     hello_read_init   (struct conn *c);
/** retorna CONN_HELLO_READ, CONN_HELLO_WRITE o CONN_ERROR */
unsigned hello_read_process(struct conn *c);
/** respuesta enviada. Retorna CONN_AUTH_READ, CONN_REQUEST_READ o CONN_LINGER (0xFF) */
unsigned hello_write_done  (struct conn *c);

/** CONN_AUTH_READ */
void     auth_read_init   (struct conn *c);
/** retorna CONN_AUTH_READ, CONN_AUTH_WRITE o CONN_ERROR */
unsigned auth_read_process(struct conn *c);
/** respuesta enviada. Retorna CONN_REQUEST_READ o CONN_LINGER (credenciales inválidas) */
unsigned auth_write_done  (struct conn *c);

/** CONN_REQUEST_READ */
void     request_read_init   (struct conn *c);
/** retorna CONN_REQUEST_READ, CONN_RESOLVING, CONN_CONNECTING o CONN_REPLY_WRITE */
unsigned request_read_process(struct conn *c);

/** CONN_RESOLVING */
/** llegó el resultado. Retorna CONN_CONNECTING o CONN_REPLY_WRITE */
unsigned resolve_done   (struct conn *c);
/** venció el plazo. Responde 0x01. El job puede seguir en vuelo: lo maneja conn.c */
unsigned resolve_timeout(struct conn *c);

/**
 * Únicos lugares que arman la respuesta al pedido. Cuentan la métrica y escriben en
 * el registro de acceso; por eso nadie más debe llamar a reply_marshall(). Retornan
 * CONN_REPLY_WRITE. handshake_succeed() además marca c->connected.
 */
unsigned handshake_succeed(struct conn *c);
unsigned handshake_fail   (struct conn *c, enum socks_reply code);

/** respuesta enviada. Retorna CONN_COPY si fue exitosa o CONN_LINGER si no */
unsigned reply_write_done(struct conn *c);

#endif
