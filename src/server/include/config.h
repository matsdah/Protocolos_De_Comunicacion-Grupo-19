#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#include "args.h"
#include "socks5.h"

/**
 * config.h - configuración del servidor. Dueño: Santi.
 *
 * Los demás la leen con config_get(). Solo mng (Mats) la modifica, con config_set().
 *
 * Solo se usa desde el hilo principal: no hay locks.
 */

/* ---- Constantes: no cambian en ejecución ------------------------------------- */

/** cada cuánto se revisan los plazos, como máximo */
#define CONFIG_TICK_MS              1000
/** espera para cerrar ordenadamente ante SIGTERM (decisión 12) */
#define CONFIG_SHUTDOWN_GRACE_MS    5000
/** plazo para enviar una respuesta de error y para que el cliente cierre. Suman
 *  menos de los 10 s que exige RFC 1928 */
#define CONFIG_REPLY_TIMEOUT_MS     6000
#define CONFIG_LINGER_TIMEOUT_MS    2000

#define CONFIG_RESOLVER_WORKERS     32
/** pedidos de DNS en espera; con la cola llena se responde 0x01 (decisión 5) */
#define CONFIG_RESOLVER_QUEUE_MAX   1024
#define CONFIG_MNG_SESSIONS_MAX     16

/** descriptores que no son de clientes (decisión 20) */
#define CONFIG_FD_RESERVE           128
/** hasta dónde se sube el límite de descriptores */
#define CONFIG_FD_TARGET            10240
/** lo que exige el enunciado */
#define CONFIG_CLIENTS_REQUIRED     500

#define CONFIG_BUFFER_MIN           1024
#define CONFIG_BUFFER_MAX           (1024 * 1024)

#define CONFIG_ACCESS_LOG_PATH      "access.log"
#define CONFIG_CREDENTIALS_LOG_PATH "credentials.log"

_Static_assert(CONFIG_BUFFER_MIN >= SOCKS_MSG_MAX, "el buffer no alcanza para un mensaje");
/** dos ticks de margen: cada plazo se detecta con hasta un tick de demora */
_Static_assert(CONFIG_REPLY_TIMEOUT_MS + CONFIG_LINGER_TIMEOUT_MS + 2 * CONFIG_TICK_MS <= 10000,
               "RFC 1928: cerrar como máximo a los 10 s");

/* ---- Valores modificables en ejecución --------------------------------------- */

/**
 * Agregar una opción es agregar un campo acá y una fila en la tabla de config.c: ni
 * mng ni el protocolo cambian, porque trabajan por nombre.
 *
 * Cuándo hace efecto un cambio:
 *   - plazos: al entrar una conexión al próximo estado que los use;
 *   - buffer_size y dissectors_enabled: en conexiones nuevas;
 *   - allow_no_auth y max_clients: en el acto.
 */
struct config {
    unsigned handshake_timeout_ms;
    /** decisión 5: 10 s por defecto */
    unsigned dns_timeout_ms;
    unsigned connect_attempt_timeout_ms;
    unsigned connect_total_timeout_ms;
    unsigned idle_timeout_ms;

    /** bytes por sentido, entre CONFIG_BUFFER_MIN y CONFIG_BUFFER_MAX */
    size_t   buffer_size;
    /** nunca mayor que lo calculado al arrancar (fd_limits.h) */
    unsigned max_clients;

    /** permite el método 0x00 (decisión 3) */
    bool     allow_no_auth;
    /** -N lo desactiva */
    bool     dissectors_enabled;
};

enum config_status {
    CONFIG_OK,
    /** no existe la opción */
    CONFIG_UNKNOWN,
    /** no se entiende el valor */
    CONFIG_INVALID,
    /** fuera de los límites permitidos */
    CONFIG_OUT_OF_RANGE,
};

/** valores por defecto más lo indicado en la línea de comandos */
void config_init(const struct socks5args *args, unsigned clients_ceiling);

/**
 * Valores vigentes. El puntero es siempre válido y refleja los cambios: no hay que
 * guardar copias, salvo que el valor deba quedar fijo para una conexión.
 */
const struct config *config_get(void);

/** cambia una opción a partir de texto. Si falla no cambia nada */
enum config_status config_set(const char *name, const char *value);

/** recorre las opciones en orden estable, con su valor como texto */
typedef void (*config_visitor)(const char *name, const char *value, void *ctx);
void config_foreach(config_visitor visit, void *ctx);

#endif
