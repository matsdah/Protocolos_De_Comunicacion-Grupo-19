#ifndef CLIENT_ARGS_H
#define CLIENT_ARGS_H

#include <stdbool.h>

/**
 * client_args.h - línea de comandos del cliente de administración. Dueño: Mats.
 *
 *   client [-h] [-v] [-L dirección] [-P puerto] <subcomando> [operandos]
 *
 * Usa las mismas letras que el servidor para la administración (-L, -P), según las
 * convenciones de utilidades POSIX (getopt). Cada invocación ejecuta un solo subcomando
 * (decisión 8): el usuario no escribe el protocolo, el cliente lo arma.
 */

/** códigos de salida (decisión 8) */
enum client_exit {
    /** respuesta de éxito completa; también -h y -v */
    CLIENT_EXIT_OK      = 0,
    /** el subcomando recibió un -ERR completo (por ejemplo, USER_EXISTS) */
    CLIENT_EXIT_REFUSED = 1,
    /** uso incorrecto, subcomando desconocido u operando inválido: no se envió nada */
    CLIENT_EXIT_USAGE   = 2,
    /** sin sesión o sin resultado confirmado: conexión, credenciales, saludo, plazo,
     *  respuesta incompleta o mal formada, o BUSY/TIMEOUT del servidor antes del resultado */
    CLIENT_EXIT_SESSION = 3,
};

/** un subcomando y cómo se traduce al protocolo (docs/protocolo-mng.txt §4) */
struct client_subcmd {
    /** nombre en la línea de comandos: "add-user" */
    const char *name;
    /** palabra clave del protocolo: "ADDUSER" */
    const char *keyword;
    /** cantidad exacta de operandos */
    int         nargs;
    /** responde una lista terminada en "." (protocolo §2.3) */
    bool        list;
    /** cambia el estado del servidor: si se corta antes de la respuesta, queda sin confirmar */
    bool        modifies;
    /** forma de uso, para la ayuda: "add-user <usuario> <clave>" */
    const char *usage;
};

struct client_args {
    /** dirección IPv4 o IPv6 numérica del servidor de administración */
    const char                 *addr;
    unsigned short              port;
    const struct client_subcmd *cmd;
    /** los cmd->nargs operandos, ya validados */
    char                      **operands;
};

/**
 * Interpreta argc/argv y valida los operandos antes de conectar. Ante -h o -v imprime y
 * termina con 0; ante un error, explica por stderr y termina con CLIENT_EXIT_USAGE.
 */
void client_args_parse(int argc, char **argv, struct client_args *out);

/**
 * true si `s` puede ir como argumento del protocolo: no vacío y solo bytes 0x21 a 0x7E (sin
 * espacios, que separan argumentos, ni CR, LF u otros de control, que cortarían la línea).
 */
bool client_args_valid_token(const char *s);

#endif
