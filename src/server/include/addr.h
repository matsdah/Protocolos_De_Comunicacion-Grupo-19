#ifndef ADDR_H
#define ADDR_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

/**
 * addr.h - utilidades sobre direcciones. Dueño: Santi.
 *
 * Existe para que registro, métricas y políticas muestren y comparen las
 * direcciones igual. Como se escucha en "::" con IPV6_V6ONLY=0 (decisión 9), un
 * cliente IPv4 llega como ::ffff:1.2.3.4: sin normalizar, la misma dirección
 * aparecería de dos formas.
 */

/** espacio para "[IPv6]:puerto" */
#define ADDR_STR_MAX (INET6_ADDRSTRLEN + sizeof("[]:65535"))

/**
 * Escribe "1.2.3.4:80" o "[::1]:80". Las direcciones IPv4 mapeadas se muestran
 * como IPv4. Con `sa` NULL o de otra familia escribe "-". Retorna `buf`.
 *
 * No usar sockaddr_to_human (netutils): escribe "::1:80", que es ambiguo.
 */
const char *addr_to_str(const struct sockaddr *sa, char *buf, size_t size);

/**
 * Copia `in` en `out` convirtiendo las IPv4 mapeadas a AF_INET. Retorna el largo
 * del resultado, o 0 si la familia no es IPv4 ni IPv6.
 */
socklen_t addr_normalize(const struct sockaddr *in, struct sockaddr_storage *out);

/** puerto en orden de host, 0 si la familia no es IPv4 ni IPv6 */
uint16_t addr_port(const struct sockaddr *sa);

/** compara solo la IP (no el puerto), normalizando antes */
bool addr_same_ip(const struct sockaddr *a, const struct sockaddr *b);

/** es un comodín: 0.0.0.0 o ::, normalizando antes (::ffff:0.0.0.0 también) */
bool addr_is_unspecified(const struct sockaddr *sa);

#endif
