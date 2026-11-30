#ifndef CREDENTIALS_LOG_H
#define CREDENTIALS_LOG_H

#include <stdbool.h>

#include "access_log.h"

/**
 * credentials_log.h - credenciales capturadas (segunda entrega). Dueño: Mats.
 *
 * Va en un archivo aparte con permisos 0600: contiene contraseñas. Mismas reglas de
 * escapado que access_log.h.
 */
bool credentials_log_init(const char *path);
void credentials_log_destroy(void);

/** `accepted`: si el servidor respondió +OK a la contraseña */
void credentials_log_write(const struct access_info *conn, const char *protocol,
                           const char *user, const char *pass, bool accepted);

void credentials_log_flush(void);

#endif
