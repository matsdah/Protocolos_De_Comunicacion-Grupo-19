#include "access_log.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>

#include "addr.h"
#include "log_buffer.h"

/*
 * Formato: docs/contratos.md, "Formato de access.log". Una línea por evento, 11
 * columnas separadas por TAB, '-' en lo que no corresponde.
 */

static struct log_buffer file = { .fd = -1 };

/** línea en armado. Si algo no entra se trunca: nunca se escribe fuera */
struct line {
    char   buf[LOG_LINE_MAX];
    size_t len;
};

static void
put(struct line *l, const char *fmt, ...) {
    if(l->len >= sizeof(l->buf)) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(l->buf + l->len, sizeof(l->buf) - l->len, fmt, ap);
    va_end(ap);
    if(n > 0) {
        l->len += (size_t)n;
        if(l->len >= sizeof(l->buf)) {
            l->len = sizeof(l->buf) - 1;
        }
    }
}

static void
put_escaped(struct line *l, const char *s) {
    if(l->len < sizeof(l->buf)) {
        l->len += log_buffer_escape(l->buf + l->len, sizeof(l->buf) - l->len, s);
    }
}

static void
put_addr(struct line *l, const struct sockaddr *sa) {
    char str[ADDR_STR_MAX];
    put(l, "\t%s", addr_to_str(sa, str, sizeof(str)));
}

static const char *
event_name(enum access_event event) {
    switch(event) {
        case ACCESS_AUTH_FAIL: return "AUTH_FAIL";
        case ACCESS_REJECT:    return "REJECT";
        case ACCESS_CONNECT:   return "CONNECT";
        case ACCESS_CLOSE:     return "CLOSE";
    }
    return "-";
}

bool
access_log_init(const char *path) {
    return log_buffer_open(&file, path, 0644, false);
}

void
access_log_destroy(void) {
    log_buffer_close(&file);
}

void
access_log_write(enum access_event event, const struct access_info *info) {
    struct line l = { .len = 0 };
    char ts[LOG_TIMESTAMP_MAX];

    log_buffer_timestamp(ts, sizeof(ts));

    // 1-3: fecha, evento, id de conexión
    put(&l, "%s\t%s\t%" PRIu64 "\t", ts, event_name(event), info->conn_id);
    // 4: usuario (viene de la red: se escapa)
    put_escaped(&l, info->user);
    // 5: origen del cliente
    put_addr(&l, info->client);
    // 6: destino pedido por nombre, o '-' si pidió una IP
    put(&l, "\t");
    if(info->fqdn != NULL) {
        put_escaped(&l, info->fqdn);
        put(&l, ":%u", (unsigned)info->dst_port);
    } else {
        put(&l, "-");
    }
    // 7: última IP de destino intentada
    put_addr(&l, info->origin);
    // 8: código de respuesta
    if(event == ACCESS_AUTH_FAIL) {
        put(&l, "\t-");
    } else {
        put(&l, "\t%02x", (unsigned)info->reply);
    }
    // 9-11: bytes y duración, solo al cerrar
    if(event == ACCESS_CLOSE) {
        put(&l, "\t%" PRIu64 "\t%" PRIu64 "\t%" PRId64,
            info->bytes_c2o, info->bytes_o2c, info->duration_ms);
    } else {
        put(&l, "\t-\t-\t-");
    }
    put(&l, "\n");

    // Si se truncó, la línea igual debe terminar en '\n'.
    if(l.buf[l.len - 1] != '\n') {
        l.buf[l.len - 1] = '\n';
    }
    log_buffer_append(&file, l.buf, l.len);
}

void
access_log_flush(void) {
    log_buffer_flush(&file);
}
