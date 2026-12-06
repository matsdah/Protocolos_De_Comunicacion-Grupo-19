/**
 * policy.c - destinos prohibidos. Dueño: Tony.
 */
#include "policy.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>

#include "addr.h"

/**
 * Destinos prohibidos (decisión 15). Se rechaza un destino si su puerto es el de la
 * administración y además:
 *
 *   1. es la misma IP que la administración, normalizada (::ffff:127.0.0.1 = 127.0.0.1);
 *   2. es 0.0.0.0 o ::, que al conectar equivalen a la propia máquina;
 *   3. la administración escucha en un comodín y el destino es loopback.
 *
 * La regla 3 cubre solo loopback: policy.h no define qué es "local" (R-11). La
 * propuesta en curso (opción D) es que la administración no pueda escuchar en un
 * comodín; si se adopta, esta regla queda como defensa por si main cambia.
 *
 * Solo se usa desde el hilo principal: no hay locks.
 */

/** dirección de la administración, normalizada. Es una copia: no se guardan punteros */
static struct sockaddr_storage mng;
static bool                    mng_set;
static bool                    mng_wildcard;

/** 0.0.0.0 o :: (después de normalizar, ::ffff:0.0.0.0 ya es 0.0.0.0) */
static bool
policy_is_unspecified(const struct sockaddr_storage *ss) {
    if(ss->ss_family == AF_INET) {
        return ((const struct sockaddr_in *)ss)->sin_addr.s_addr == htonl(INADDR_ANY);
    }
    if(ss->ss_family == AF_INET6) {
        return IN6_IS_ADDR_UNSPECIFIED(&((const struct sockaddr_in6 *)ss)->sin6_addr);
    }
    return false;
}

/** 127.0.0.0/8 (incluye las mapeadas, ya normalizadas) */
static bool
policy_is_loopback4(const struct sockaddr_storage *ss) {
    return ss->ss_family == AF_INET
        && (ntohl(((const struct sockaddr_in *)ss)->sin_addr.s_addr) >> 24) == 127;
}

/** ::1 */
static bool
policy_is_loopback6(const struct sockaddr_storage *ss) {
    return ss->ss_family == AF_INET6
        && IN6_IS_ADDR_LOOPBACK(&((const struct sockaddr_in6 *)ss)->sin6_addr);
}

void
policy_set_management(const struct sockaddr *addr) {
    mng_set      = addr != NULL && addr_normalize(addr, &mng) != 0;
    mng_wildcard = mng_set && policy_is_unspecified(&mng);
}

bool
policy_allows(const struct sockaddr *dst) {
    // Primero el destino: connect.c solo consulta direcciones IP, así que cualquier
    // otra cosa se rechaza, haya o no administración registrada (R-12).
    struct sockaddr_storage d;
    if(dst == NULL || addr_normalize(dst, &d) == 0) {
        return false;
    }
    if(!mng_set) {
        // no hay administración que proteger
        return true;
    }

    const struct sockaddr *dsa = (const struct sockaddr *)&d;
    const struct sockaddr *msa = (const struct sockaddr *)&mng;
    if(addr_port(dsa) != addr_port(msa)) {
        return true;
    }

    // regla 1
    if(addr_same_ip(dsa, msa)) {
        return false;
    }
    // regla 2
    if(policy_is_unspecified(&d)) {
        return false;
    }
    // regla 3, limitada a loopback (R-11). Un comodín IPv6 acepta también IPv4 porque
    // listener.c deja IPV6_V6ONLY en 0; uno IPv4 acepta solo IPv4.
    if(mng_wildcard) {
        if(policy_is_loopback4(&d)) {
            return false;
        }
        if(mng.ss_family == AF_INET6 && policy_is_loopback6(&d)) {
            return false;
        }
    }
    return true;
}
