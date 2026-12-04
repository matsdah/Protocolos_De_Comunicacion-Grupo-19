#ifndef RESOLVER_H
#define RESOLVER_H

#include <netdb.h>
#include <stdbool.h>
#include <stdint.h>

#include "selector.h"

/**
 * resolver.h - resolución de nombres sin bloquear el selector (decisión 5). Dueño: Tony.
 *
 * Lo usan handshake.c (Tony) y conn.c (Santi).
 *
 * Un pool de hilos ejecuta getaddrinfo(). Cuando termina, notifica al selector
 * con selector_notify_block() y el hilo principal recibe el evento `block` en el
 * fd con el que se hizo el pedido.
 *
 * REGLAS
 *
 *  1. Todas estas funciones se llaman solo desde el hilo principal.
 *
 *  2. El hilo del pool no toca nada fuera del job: ni la conexión, ni métricas, ni
 *     registros. El job guarda copias, nunca punteros a memoria de la conexión.
 *
 *  3. Mientras haya un job en vuelo el fd NO se cierra. El aviso viaja por número
 *     de fd: si se cerrara, el kernel podría dárselo a otra conexión y el aviso
 *     llegaría a quien no corresponde.
 *
 *  4. Cada job termina exactamente una vez, con resolver_take() o con
 *     resolver_cancel() == true. Después de eso el puntero deja de ser válido.
 *
 * PARA LA IMPLEMENTACIÓN
 *
 *  - El hilo del pool notifica con el mutex del resolver tomado: así
 *    resolver_destroy() garantiza que después de retornar nadie toca el selector.
 *    El orden es mutex del resolver -> mutex del selector. Es seguro porque el
 *    selector llama a los handlers sin su mutex tomado.
 *
 *  - Los hilos bloquean todas las señales (pthread_sigmask): SIGTERM y SIGINT deben
 *    llegarle al hilo principal.
 *
 *  - Si selector_notify_block() falla por memoria hay que reintentar, soltando el
 *    mutex entre intentos. Si el aviso se pierde, la conexión queda retenida para
 *    siempre.
 */

/** pedido en curso. Opaco */
struct resolver_job;

enum resolver_status {
    RESOLVER_OK,
    /** la cola está llena */
    RESOLVER_FULL,
    /** sin memoria, o el pool no está iniciado */
    RESOLVER_ERROR,
};

/** crea el pool. Llamar después de selector_init(): los hilos heredan la máscara */
bool resolver_init(unsigned workers, unsigned queue_max);

/**
 * Detiene el pool. Al retornar ningún hilo volverá a usar el selector ni a notificar.
 * Espera (pthread_join) a los hilos ociosos, que terminan enseguida; si no, los
 * sanitizers informan fugas de los datos por hilo de glibc. No espera a los que estén
 * dentro de getaddrinfo(), que no se puede interrumpir: los deja con pthread_detach.
 * Los jobs sin terminar dejan de ser válidos. Llamar antes de selector_destroy().
 */
void resolver_destroy(void);

/**
 * Encola la resolución de `host` y retorna sin esperar. Copia `host`.
 *
 * Con RESOLVER_OK deja el job en `*job` y habrá exactamente un evento `block` en
 * `fd`, salvo que se cancele. Con otro resultado `*job` queda en NULL y no hay evento.
 */
enum resolver_status resolver_submit(fd_selector s, int fd, const char *host, uint16_t port,
                                     struct resolver_job **job);

/**
 * Retira el resultado. Llamar solo al recibir el evento `block`. Deja `*job` en NULL.
 *
 * Retorna 0 y la lista en `*result` (quien llama la libera con freeaddrinfo), o un
 * código EAI_* con `*result` en NULL.
 */
int resolver_take(struct resolver_job **job, struct addrinfo **result);

/**
 * Intenta cancelar.
 *
 * true:  no había empezado. No habrá evento `block`, el fd se puede cerrar y `*job`
 *        queda en NULL.
 * false: está en vuelo o ya terminó. El evento `block` VA a llegar: hay que retener
 *        el fd y entonces llamar a resolver_take(). `*job` sigue siendo válido.
 */
bool resolver_cancel(struct resolver_job **job);

#endif
