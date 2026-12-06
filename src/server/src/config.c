/**
 * config.c - configuración del servidor. Dueño: Santi.
 */
#include "config.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/**
 * Valores aceptados en SET: números decimales sin signo ni sufijos, y true/false (sin
 * distinguir mayúsculas). Un número que no entra en el tipo es OUT_OF_RANGE.
 */

enum option_type {
    OPTION_UINT,
    OPTION_SIZE,
    OPTION_BOOL,
};

struct option {
    const char        *name;
    enum option_type   type;
    size_t             offset;
    /** inclusivos; no se usan en los booleanos */
    unsigned long long min;
    unsigned long long max;
    /** reemplaza a `max` si no es NULL: se conoce recién al arrancar */
    const unsigned    *max_ref;
};

/** Mínimo un tick: se revisan una vez por tick. Máximos acotados ante errores de tipeo. */
#define TIMEOUT_MIN_MS          CONFIG_TICK_MS
#define HANDSHAKE_TIMEOUT_MAX   (5 * 60 * 1000)
#define DNS_TIMEOUT_MAX         (60 * 1000)
#define ATTEMPT_TIMEOUT_MAX     (60 * 1000)
#define CONNECT_TIMEOUT_MAX     (5 * 60 * 1000)
#define IDLE_TIMEOUT_MAX        (24 * 60 * 60 * 1000)

_Static_assert(IDLE_TIMEOUT_MAX <= UINT_MAX && CONNECT_TIMEOUT_MAX <= UINT_MAX,
               "los plazos son unsigned");

/** de fd_limits: tope de max_clients */
static unsigned ceiling;

#define FIELD(f) offsetof(struct config, f)

/** Orden en que las muestra CONFIG. */
static const struct option options[] = {
    { "handshake_timeout_ms",       OPTION_UINT, FIELD(handshake_timeout_ms),
      TIMEOUT_MIN_MS, HANDSHAKE_TIMEOUT_MAX, NULL },
    { "dns_timeout_ms",             OPTION_UINT, FIELD(dns_timeout_ms),
      TIMEOUT_MIN_MS, DNS_TIMEOUT_MAX,       NULL },
    { "connect_attempt_timeout_ms", OPTION_UINT, FIELD(connect_attempt_timeout_ms),
      TIMEOUT_MIN_MS, ATTEMPT_TIMEOUT_MAX,   NULL },
    { "connect_total_timeout_ms",   OPTION_UINT, FIELD(connect_total_timeout_ms),
      TIMEOUT_MIN_MS, CONNECT_TIMEOUT_MAX,   NULL },
    { "idle_timeout_ms",            OPTION_UINT, FIELD(idle_timeout_ms),
      TIMEOUT_MIN_MS, IDLE_TIMEOUT_MAX,      NULL },
    { "buffer_size",                OPTION_SIZE, FIELD(buffer_size),
      CONFIG_BUFFER_MIN, CONFIG_BUFFER_MAX,  NULL },
    { "max_clients",                OPTION_UINT, FIELD(max_clients),
      1, 0, &ceiling },
    { "allow_no_auth",              OPTION_BOOL, FIELD(allow_no_auth),        0, 0, NULL },
    { "dissectors_enabled",         OPTION_BOOL, FIELD(dissectors_enabled),   0, 0, NULL },
};

#define OPTIONS_COUNT (sizeof(options) / sizeof(options[0]))

#define VALUE_STR_MAX 32

static struct config current;

void
config_init(const struct socks5args *args, unsigned clients_ceiling) {
    ceiling = clients_ceiling;
    current = (struct config) {
        .handshake_timeout_ms       = 10 * 1000,
        .dns_timeout_ms             = 10 * 1000,
        .connect_attempt_timeout_ms = 5 * 1000,
        .connect_total_timeout_ms   = 20 * 1000,
        .idle_timeout_ms            = 300 * 1000,
        .buffer_size                = 16 * 1024,
        .max_clients                = clients_ceiling,
        .allow_no_auth              = false,
        .dissectors_enabled         = args->disectors_enabled,
    };
}

const struct config *
config_get(void) {
    return &current;
}

static const struct option *
find_option(const char *name) {
    for(size_t i = 0; i < OPTIONS_COUNT; i++) {
        if(strcmp(options[i].name, name) == 0) {
            return &options[i];
        }
    }
    return NULL;
}

/** strtoull solo aceptaría espacios, signo ("-1" da el máximo) y prefijos */
static enum config_status
parse_number(const char *value, unsigned long long *out) {
    if(value[0] == '\0') {
        return CONFIG_INVALID;
    }
    for(const char *p = value; *p != '\0'; p++) {
        if(*p < '0' || *p > '9') {
            return CONFIG_INVALID;
        }
    }
    errno = 0;
    *out = strtoull(value, NULL, 10);
    return errno == ERANGE ? CONFIG_OUT_OF_RANGE : CONFIG_OK;
}

static enum config_status
parse_bool(const char *value, bool *out) {
    if(strcasecmp(value, "true") == 0) {
        *out = true;
        return CONFIG_OK;
    }
    if(strcasecmp(value, "false") == 0) {
        *out = false;
        return CONFIG_OK;
    }
    return CONFIG_INVALID;
}

enum config_status
config_set(const char *name, const char *value) {
    if(name == NULL) {
        return CONFIG_UNKNOWN;
    }
    const struct option *opt = find_option(name);
    if(opt == NULL) {
        return CONFIG_UNKNOWN;
    }
    if(value == NULL) {
        return CONFIG_INVALID;
    }

    uint8_t *field = (uint8_t *)&current + opt->offset;

    if(opt->type == OPTION_BOOL) {
        bool b;
        const enum config_status st = parse_bool(value, &b);
        if(st == CONFIG_OK) {
            *(bool *)field = b;
        }
        return st;
    }

    unsigned long long n;
    const enum config_status st = parse_number(value, &n);
    if(st != CONFIG_OK) {
        return st;
    }
    const unsigned long long max = opt->max_ref != NULL ? *opt->max_ref : opt->max;
    if(n < opt->min || n > max) {
        return CONFIG_OUT_OF_RANGE;
    }
    // Los rangos entran en el tipo del campo: no trunca.
    if(opt->type == OPTION_UINT) {
        *(unsigned *)field = (unsigned)n;
    } else {
        *(size_t *)field = (size_t)n;
    }
    return CONFIG_OK;
}

void
config_foreach(config_visitor visit, void *ctx) {
    char value[VALUE_STR_MAX];
    const uint8_t *base = (const uint8_t *)&current;

    for(size_t i = 0; i < OPTIONS_COUNT; i++) {
        const struct option *opt = &options[i];
        const uint8_t *field = base + opt->offset;

        switch(opt->type) {
            case OPTION_UINT:
                snprintf(value, sizeof(value), "%u", *(const unsigned *)field);
                break;
            case OPTION_SIZE:
                snprintf(value, sizeof(value), "%zu", *(const size_t *)field);
                break;
            case OPTION_BOOL:
                snprintf(value, sizeof(value), "%s", *(const bool *)field ? "true" : "false");
                break;
        }
        visit(opt->name, value, ctx);
    }
}
