#ifndef CLIENT_ARGS_H
#define CLIENT_ARGS_H

/**
 * client_args.h - línea de comandos del cliente de administración. Dueño: Mats.
 *
 * Usa las mismas letras que el servidor para la administración (-L, -P), según
 * las convenciones de utilidades POSIX (getopt).
 */
struct client_args {
    /** dirección del servidor de administración: IP o nombre */
    const char    *addr;
    unsigned short port;
};

/** interpreta argc/argv. Ante -h, -v o un error imprime y termina el proceso */
void client_args_parse(int argc, char **argv, struct client_args *out);

#endif
