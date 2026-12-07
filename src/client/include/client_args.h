#ifndef CLIENT_ARGS_H
#define CLIENT_ARGS_H
#include <stdbool.h>

/**
 * client_args.h - línea de comandos del cliente de administración.
 * 
 *   client [-h] [-v] [-L dirección] [-P puerto] <subcomando> [operandos]
 *
 */

/* códigos de salida */
enum client_exit {
    /* respuesta de éxito completa; también -h y -v */
    CLIENT_EXIT_OK = 0,

    /* el subcomando recibió un -ERR completo (por ejemplo, USER_EXISTS) */
    CLIENT_EXIT_REFUSED = 1,

    /* uso incorrecto, subcomando desconocido u operando inválido: no se envió nada */
    CLIENT_EXIT_USAGE = 2,

    /* sin sesión o sin resultado confirmado: conexión, credenciales, saludo, plazo,
     *  respuesta incompleta o mal formada, o BUSY/TIMEOUT del servidor antes del resultado */
    CLIENT_EXIT_SESSION = 3,
};

/* un subcomando y cómo se traduce al protocolo */
struct client_subcmd {
    /* nombre en la línea de comandos: "add-user" */
    const char *name;

    /* palabra clave del protocolo: "ADDUSER" */
    const char *keyword;

    /* cantidad exacta de operandos */
    int nargs;

    /* responde una lista terminada en "."*/
    bool list;

    /* cambia el estado del servidor: si se corta antes de la respuesta, queda sin confirmar */
    bool modifies;

    /* forma de uso, para la ayuda: "add-user <usuario> <clave>" */
    const char *usage;
};

struct client_args {
    /* dirección IPv4 o IPv6 numérica del servidor de administración */
    const char *addr;
    unsigned short port;
    const struct client_subcmd *cmd;
    /* los cmd->nargs operandos, ya validados */
    char **operands;
};

/**
 * Interpreta argc/argv y valida los operandos antes de conectar. 
 * Ante -h o -v imprime y termina con 0.
 * Ante un error, explica por stderr y termina con CLIENT_EXIT_USAGE.
 */
void client_args_parse(int argc, char **argv, struct client_args *out);

/**
 * true si `s` puede ir como argumento del protocolo.
 */
bool client_args_valid_token(const char *s);

#endif
