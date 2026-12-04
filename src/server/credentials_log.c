/**
 * credentials_log.c - credenciales capturadas (segunda entrega). Dueño: Mats.
 */
#include "credentials_log.h"

#include <inttypes.h>

#include "addr.h"
#include "log_buffer.h"

/**
 * Formato: docs/contratos.md, "Formato de credentials.log". Una línea por
 * credencial capturada, 10 columnas separadas por TAB. El archivo queda en 0600
 * aunque ya existiera: contiene contraseñas.
 */

static struct log_buffer file = { .fd = -1 };

bool
credentials_log_init(const char *path) {
    return log_buffer_open(&file, path, 0600, true);
}

void
credentials_log_destroy(void) {
    log_buffer_close(&file);
}

void
credentials_log_write(const struct access_info *conn, const char *protocol,
                      const char *user, const char *pass, bool accepted) {
    struct log_buffer_line l = { .len = 0 };
    char ts[LOG_TIMESTAMP_MAX];
    char client[ADDR_STR_MAX];
    char origin[ADDR_STR_MAX];

    log_buffer_timestamp(ts, sizeof(ts));
    addr_to_str(conn->client, client, sizeof(client));
    addr_to_str(conn->origin, origin, sizeof(origin));

    // 1-2: fecha, id de conexión
    log_buffer_put(&l, "%s\t%" PRIu64 "\t", ts, conn->conn_id);
    // 3: usuario del proxy
    log_buffer_put_escaped(&l, conn->user);
    // 4: origen del cliente
    log_buffer_put(&l, "\t%s\t", client);
    // 5: destino pedido por nombre, o '-' si pidió una IP
    if(conn->fqdn != NULL) {
        log_buffer_put_escaped(&l, conn->fqdn);
        log_buffer_put(&l, ":%u", (unsigned)conn->dst_port);
    } else {
        log_buffer_put(&l, "-");
    }
    // 6: IP de destino
    log_buffer_put(&l, "\t%s\t", origin);
    // 7-9: protocolo, usuario y contraseña capturados (todo viene de la red)
    log_buffer_put_escaped(&l, protocol);
    log_buffer_put(&l, "\t");
    log_buffer_put_escaped(&l, user);
    log_buffer_put(&l, "\t");
    log_buffer_put_escaped(&l, pass);
    // 10: si el servidor aceptó las credenciales
    log_buffer_put(&l, "\t%s", accepted ? "OK" : "ERR");
    log_buffer_append_line(&file, &l);
}

void
credentials_log_flush(void) {
    log_buffer_flush(&file);
}
