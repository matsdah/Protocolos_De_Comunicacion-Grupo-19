#ifndef ARGS_H
#define ARGS_H

#include <stdbool.h>

/**
 * args.h - línea de comandos del servidor. Origen: cátedra. Dueño: Santi.
 */

/** usuarios que se pueden pasar con -u */
#define MAX_USERS 10

struct users {
    char *name;
    char *pass;
};

struct socks5args {
    char          *socks_addr;
    unsigned short socks_port;

    char          *mng_addr;
    unsigned short mng_port;

    bool           disectors_enabled;

    struct users   users[MAX_USERS];
};

/**
 * Interpreta la línea de comandos (argc, argv) llenando `args` con los valores por
 * defecto o lo indicado. Puede terminar el proceso (-h, -v o un error).
 */
void parse_args(const int argc, char **argv, struct socks5args *args);

#endif
