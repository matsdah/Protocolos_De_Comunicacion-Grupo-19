/**
 * client_args.c - línea de comandos del cliente de administración. Dueño: Mats.
 */
#include "client_args.h"

#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mng_proto.h"

/** subcomandos, en el orden de la ayuda */
static const struct client_subcmd subcmds[] = {
    { "add-user", MNG_CMD_ADDUSER, 2, false, true,  "add-user <usuario> <clave>" },
    { "del-user", MNG_CMD_DELUSER, 1, false, true,  "del-user <usuario>" },
    { "passwd",   MNG_CMD_PASSWD,  2, false, true,  "passwd <usuario> <clave>" },
    { "users",    MNG_CMD_USERS,   0, true,  false, "users" },
    { "metrics",  MNG_CMD_METRICS, 0, true,  false, "metrics" },
    { "config",   MNG_CMD_CONFIG,  0, true,  false, "config" },
    { "set",      MNG_CMD_SET,     2, false, true,  "set <opción> <valor>" },
};

#define SUBCMD_COUNT (sizeof(subcmds) / sizeof(subcmds[0]))

static void usage(const char *progname, int status){
    if(status != CLIENT_EXIT_OK){
        fprintf(stderr, "Uso: %s [-h] [-v] [-L dirección] [-P puerto] <subcomando> "
                "[operandos]\n%s -h muestra los subcomandos y las opciones.\n",
                progname, progname);
        exit(status);
    }
    FILE *f = stdout;
    fprintf(f,
            "Uso: %s [-h] [-v] [-L dirección] [-P puerto] <subcomando> [operandos]\n"
            "\n"
            "Cliente de administración del proxy SOCKSv5. Cada invocación ejecuta un\n"
            "subcomando y termina.\n"
            "\n"
            "Subcomandos:\n", progname);
    for(size_t i = 0; i < SUBCMD_COUNT; i++){
        fprintf(f, "   %s\n", subcmds[i].usage);
    }
    fprintf(f,
            "\n"
            "metrics y config imprimen una línea \"clave valor\" por dato; users, un usuario\n"
            "por línea. Los demás confirman el cambio. Los errores van a la salida de errores.\n"
            "\n"
            "   -h            Imprime esta ayuda y termina.\n"
            "   -L dirección  Dirección IPv4 o IPv6 del servicio de administración, en forma\n"
            "                 numérica, como en el servidor (por defecto %s). No acepta\n"
            "                 nombres: así no hay consultas de DNS dentro del plazo.\n"
            "   -P puerto     Puerto del servicio de administración (por defecto %d).\n"
            "   -v            Imprime la versión y termina.\n"
            "\n"
            "Credenciales del administrador: variables de entorno %s y %s.\n"
            "Plazo: 10 s en total para conectar, autenticarse y obtener la respuesta.\n"
            "\n"
            "Código de salida:\n"
            "   0  el subcomando se completó.\n"
            "   1  el servidor rechazó el subcomando (por ejemplo, el usuario ya existe).\n"
            "   2  uso incorrecto, subcomando desconocido u operando inválido.\n"
            "   3  sin conexión, credenciales ausentes o rechazadas, plazo vencido o respuesta\n"
            "      incompleta o mal formada. Si el subcomando cambiaba algo, el resultado quedó\n"
            "      sin confirmar.\n",
            MNG_DEFAULT_ADDR, MNG_DEFAULT_PORT, MNG_ENV_USER, MNG_ENV_PASS);
    exit(status);
}

static unsigned short parse_port(const char *s){
    char *end = NULL;
    errno = 0;
    const long port = strtol(s, &end, 10);
    if(end == s || *end != '\0' || errno == ERANGE || port < 1 || port > USHRT_MAX){
        fprintf(stderr, "puerto inválido: %s (debe estar entre 1 y 65535)\n", s);
        exit(CLIENT_EXIT_USAGE);
    }
    return (unsigned short)port;
}

/** la dirección tiene que ser una IP numérica, como la que acepta el servidor (listener.c) */
static void check_addr(const char *addr){
    struct addrinfo hints = {
        .ai_family   = AF_UNSPEC,
        .ai_socktype = SOCK_STREAM,
        .ai_flags    = AI_NUMERICHOST,
    };
    struct addrinfo *res = NULL;
    if(getaddrinfo(addr, NULL, &hints, &res) != 0){
        fprintf(stderr, "dirección inválida: %s (-L acepta una IPv4 o IPv6 numérica, "
                "por ejemplo 127.0.0.1 o ::1)\n", addr);
        exit(CLIENT_EXIT_USAGE);
    }
    freeaddrinfo(res);
}

bool client_args_valid_token(const char *s){
    if(s == NULL || *s == '\0'){
        return false;
    }
    for(const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++){
        if(*p < 0x21 || *p > 0x7E){
            return false;
        }
    }
    return true;
}

static const struct client_subcmd *find_subcmd(const char *name){
    for(size_t i = 0; i < SUBCMD_COUNT; i++){
        if(strcmp(subcmds[i].name, name) == 0){
            return &subcmds[i];
        }
    }
    return NULL;
}

void client_args_parse(int argc, char **argv, struct client_args *out){
    out->addr = MNG_DEFAULT_ADDR;
    out->port = MNG_DEFAULT_PORT;

    int c;
    // "+": las opciones terminan en el primer operando, que es el subcomando.
    while((c = getopt(argc, argv, "+hL:P:v")) != -1){
        switch(c){
            case 'h':
                usage(argv[0], CLIENT_EXIT_OK);
                break;
            case 'L':
                out->addr = optarg;
                break;
            case 'P':
                out->port = parse_port(optarg);
                break;
            case 'v':
                printf("client 2.0 - protocolo %s %s\n"
                       "ITBA Protocolos de Comunicación 2026/2 -- Grupo 19\n"
                       "Licencia: MIT (ver LICENSE)\n",
                       MNG_GREETING_NAME, MNG_PROTO_VERSION);
                exit(CLIENT_EXIT_OK);
            default:
                usage(argv[0], CLIENT_EXIT_USAGE);
        }
    }
    check_addr(out->addr);

    if(optind >= argc){
        fprintf(stderr, "falta el subcomando\n");
        usage(argv[0], CLIENT_EXIT_USAGE);
    }
    out->cmd = find_subcmd(argv[optind]);
    if(out->cmd == NULL){
        fprintf(stderr, "subcomando desconocido: %s\n", argv[optind]);
        usage(argv[0], CLIENT_EXIT_USAGE);
    }
    out->operands = argv + optind + 1;
    const int n = argc - optind - 1;
    if(n != out->cmd->nargs){
        fprintf(stderr, "%s lleva %d operando%s: %s\n", out->cmd->name, out->cmd->nargs,
                out->cmd->nargs == 1 ? "" : "s", out->cmd->usage);
        exit(CLIENT_EXIT_USAGE);
    }

    // Validados antes de conectar: un operando no puede agregar argumentos ni otro comando.
    size_t len = strlen(out->cmd->keyword);
    for(int i = 0; i < n; i++){
        if(!client_args_valid_token(out->operands[i])){
            fprintf(stderr, "%s: operando inválido (%d): no puede estar vacío ni tener "
                    "espacios u otros caracteres no imprimibles\n", out->cmd->name, i + 1);
            exit(CLIENT_EXIT_USAGE);
        }
        len += 1 + strlen(out->operands[i]);
    }
    if(len > MNG_LINE_MAX - 2){
        fprintf(stderr, "%s: los operandos son demasiado largos (la línea admite %d "
                "caracteres)\n", out->cmd->name, MNG_LINE_MAX - 2);
        exit(CLIENT_EXIT_USAGE);
    }
}
