/**
 * args.c - línea de comandos del servidor. Origen: cátedra. Dueño: Santi.
 */
#include "args.h"

#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned short
port(const char *s) {
    char *end = 0;
    const long sl = strtol(s, &end, 10);

    if(end == s || '\0' != *end
       || ((LONG_MIN == sl || LONG_MAX == sl) && ERANGE == errno)
       || sl < 0 || sl > USHRT_MAX) {
        fprintf(stderr, "port should in in the range of 1-65536: %s\n", s);
        exit(1);
        return 1;
    }
    return (unsigned short)sl;
}

static void
user(char *s, struct users *user) {
    char *p = strchr(s, ':');
    if(p == NULL) {
        fprintf(stderr, "password not found\n");
        exit(1);
    } else {
        *p = 0;
        p++;
        user->name = s;
        user->pass = p;
    }
}

static void
version(void) {
    fprintf(stderr, "EstoiSocks version 0.0\n"
            "ITBA Protocolos de Comunicación 2026/2 -- Grupo 19\n"
            "Licencia: MIT (ver LICENSE)\n");
}

static void
usage(const char *progname) {
    fprintf(stderr,
            "EstoiSocks: proxy SOCKSv5\n"
            "\n"
            "Usage: %s [OPTION]...\n"
            "\n"
            "   -h               Imprime la ayuda y termina.\n"
            "   -l <SOCKS addr>  Dirección donde servirá el proxy SOCKS.\n"
            "   -L <conf  addr>  Dirección donde servirá el servicio de management.\n"
            "                    IP concreta: no acepta 0.0.0.0 ni ::.\n"
            "   -N               Deshabilita los disectores de credenciales.\n"
            "   -p <SOCKS port>  Puerto entrante conexiones SOCKS.\n"
            "   -P <conf port>   Puerto entrante conexiones configuracion\n"
            "   -u <name>:<pass> Usuario y contraseña de usuario que puede usar el proxy."
            " Hasta 10.\n"
            "   -v               Imprime información sobre la versión versión y termina.\n"
            "\n",
            progname);
    exit(1);
}

void
parse_args(const int argc, char **argv, struct socks5args *args) {
    // Sobre todo para dejar en NULL los punteros de users.
    memset(args, 0, sizeof(*args));

    // "::" acepta IPv4 e IPv6 (docs/decisiones.md, 9). Originalmente "0.0.0.0".
    args->socks_addr = "::";
    args->socks_port = 1080;

    args->mng_addr = "127.0.0.1";
    args->mng_port = 8080;

    args->disectors_enabled = true;

    int c;
    int nusers = 0;

    while(true) {
        int option_index = 0;
        static struct option long_options[] = {
            { 0, 0, 0, 0 },
        };

        c = getopt_long(argc, argv, "hl:L:Np:P:u:v", long_options, &option_index);
        if(c == -1) {
            break;
        }

        switch(c) {
            case 'h':
                usage(argv[0]);
                break;
            case 'l':
                args->socks_addr = optarg;
                break;
            case 'L':
                args->mng_addr = optarg;
                break;
            case 'N':
                args->disectors_enabled = false;
                break;
            case 'p':
                args->socks_port = port(optarg);
                break;
            case 'P':
                args->mng_port = port(optarg);
                break;
            case 'u':
                if(nusers >= MAX_USERS) {
                    fprintf(stderr, "maximun number of command line users reached: %d.\n",
                            MAX_USERS);
                    exit(1);
                } else {
                    user(optarg, args->users + nusers);
                    nusers++;
                }
                break;
            case 'v':
                version();
                exit(0);
            default:
                fprintf(stderr, "unknown argument %d.\n", c);
                exit(1);
        }
    }
    if(optind < argc) {
        fprintf(stderr, "argument not accepted: ");
        while(optind < argc) {
            fprintf(stderr, "%s ", argv[optind++]);
        }
        fprintf(stderr, "\n");
        exit(1);
    }
}
