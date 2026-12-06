/**
 * client_args.c - línea de comandos del cliente de administración. Dueño: Mats.
 */
#include "client_args.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "mng_proto.h"

static void
usage(const char *progname, int status) {
    fprintf(status == EXIT_SUCCESS ? stdout : stderr,
            "Uso: %s [-h] [-v] [-L dirección] [-P puerto]\n"
            "\n"
            "Cliente de administración del proxy SOCKSv5. Lee comandos de la entrada\n"
            "estándar, uno por línea, y muestra las respuestas.\n"
            "\n"
            "   -h            Imprime esta ayuda y termina.\n"
            "   -L dirección  Dirección del servicio de administración (por defecto %s).\n"
            "   -P puerto     Puerto del servicio de administración (por defecto %d).\n"
            "   -v            Imprime la versión y termina.\n"
            "\n"
            "Credenciales del administrador: variables de entorno %s y %s.\n"
            "Código de salida: 0 si todo salió bien, 1 si algún comando respondió -ERR\n"
            "(con la entrada redirigida) y 2 si no se pudo conectar o autenticar, o si\n"
            "se perdió la conexión.\n",
            progname, MNG_DEFAULT_ADDR, MNG_DEFAULT_PORT, MNG_ENV_USER, MNG_ENV_PASS);
    exit(status);
}

static unsigned short
parse_port(const char *s) {
    char *end = NULL;
    errno = 0;
    const long port = strtol(s, &end, 10);
    if(end == s || *end != '\0' || errno == ERANGE || port < 1 || port > USHRT_MAX) {
        fprintf(stderr, "puerto inválido: %s (debe estar entre 1 y 65535)\n", s);
        exit(2);
    }
    return (unsigned short)port;
}

void
client_args_parse(int argc, char **argv, struct client_args *out) {
    out->addr = MNG_DEFAULT_ADDR;
    out->port = MNG_DEFAULT_PORT;

    int c;
    while((c = getopt(argc, argv, "hL:P:v")) != -1) {
        switch(c) {
            case 'h':
                usage(argv[0], EXIT_SUCCESS);
                break;
            case 'L':
                out->addr = optarg;
                break;
            case 'P':
                out->port = parse_port(optarg);
                break;
            case 'v':
                printf("client 1.0 - protocolo %s %s\n"
                       "ITBA Protocolos de Comunicación 2026/2\n",
                       MNG_GREETING_NAME, MNG_PROTO_VERSION);
                exit(EXIT_SUCCESS);
            default:
                usage(argv[0], 2);
        }
    }
    if(optind < argc) {
        fprintf(stderr, "argumento no aceptado: %s\n", argv[optind]);
        usage(argv[0], 2);
    }
}
