/**
 * access_log.c - registro de acceso. Dueño: Mats.
 */
#include "access_log.h"

#include <inttypes.h>

#include "addr.h"
#include "log_buffer.h"

/**
 * Formato: docs/contratos.md, "Formato de access.log". Una línea por evento, 11
 * columnas separadas por TAB, '-' en lo que no corresponde.
 */

static struct log_buffer file = { .fd = -1 };

static const char *event_name(enum access_event event){
    switch(event){
        case ACCESS_AUTH_FAIL: return "AUTH_FAIL";
        case ACCESS_REJECT: return "REJECT";
        case ACCESS_CONNECT: return "CONNECT";
        case ACCESS_CLOSE: return "CLOSE";
    }

    return "-";
}

bool access_log_init(const char *path){
    return log_buffer_open(&file, path, 0644, false);
}

void access_log_destroy(void){
    log_buffer_close(&file);
}

void access_log_write(enum access_event event, const struct access_info *info){
    struct log_buffer_line l = { .len = 0 };
    char ts[LOG_TIMESTAMP_MAX];
    char client[ADDR_STR_MAX];
    char origin[ADDR_STR_MAX];

    log_buffer_timestamp(ts, sizeof(ts));
    addr_to_str(info->client, client, sizeof(client));
    addr_to_str(info->origin, origin, sizeof(origin));

    // 1-3: fecha, evento, id de conexión
    log_buffer_put(&l, "%s\t%s\t%" PRIu64 "\t", ts, event_name(event), info->conn_id);

    // 4: usuario (viene de la red: se escapa, con su largo si puede tener ceros)
    if(info->user != NULL && info->user_len > 0){
        log_buffer_put_escaped_len(&l, info->user, info->user_len);
    }else{
        log_buffer_put_escaped(&l, info->user);
    }

    // 5: origen del cliente
    log_buffer_put(&l, "\t%s\t", client);

    // 6: destino pedido por nombre, o '-' si pidió una IP
    if(info->fqdn != NULL){
        log_buffer_put_escaped(&l, info->fqdn);
        log_buffer_put(&l, ":%u", (unsigned)info->dst_port);
    }else{
        log_buffer_put(&l, "-");
    }

    // 7: última IP de destino intentada
    log_buffer_put(&l, "\t%s", origin);

    // 8: código de respuesta
    if(event == ACCESS_AUTH_FAIL){
        log_buffer_put(&l, "\t-");
    }else{
        log_buffer_put(&l, "\t%02x", (unsigned)info->reply);
    }

    // 9-11: bytes y duración, solo al cerrar
    if(event == ACCESS_CLOSE){
        log_buffer_put(&l, "\t%" PRIu64 "\t%" PRIu64 "\t%" PRId64,
                       info->bytes_c2o, info->bytes_o2c, info->duration_ms);
    }else{
        log_buffer_put(&l, "\t-\t-\t-");
    }

    log_buffer_append_line(&file, &l);
}

void access_log_flush(void){
    log_buffer_flush(&file);
}
