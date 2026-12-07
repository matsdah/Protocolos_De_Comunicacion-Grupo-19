/**
 * main.c - servidor proxy SOCKSv5. Dueño: Santi.
 *
 * Arma los módulos en orden, corre el selector y los desarma en orden inverso. El
 * orden no es casual: está explicado en docs/contratos.md, "Arranque y cierre".
 */
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "access_log.h"
#include "addr.h"
#include "args.h"
#include "clock.h"
#include "config.h"
#include "conn.h"
#include "credentials_log.h"
#include "fd_limits.h"
#include "listener.h"
#include "metrics.h"
#include "mng.h"
#include "policy.h"
#include "resolver.h"
#include "selector.h"
#include "users.h"

/* cuántas veces pidieron terminar etoicamente. */
static volatile sig_atomic_t stop_requests = 0;


static void on_stop_signal(int signum){
    (void)signum; /* para que no aparezca un warning. */
    stop_requests++;
}


static bool install_signals(void){
    struct sigaction stop = {.sa_handler = on_stop_signal};
    struct sigaction ignore = {.sa_handler = SIG_IGN};

    sigemptyset(&stop.sa_mask);
    sigemptyset(&ignore.sa_mask);

    return sigaction(SIGTERM, &stop, NULL) == 0
        && sigaction(SIGINT, &stop, NULL) == 0
        && sigaction(SIGPIPE, &ignore, NULL) == 0;
}


/* carga los usuarios de la línea de comandos */
static bool load_users(const struct socks5args *args){
    for(size_t i = 0; i < MAX_USERS && args->users[i].name != NULL; i++){
        const enum users_status st = users_add(args->users[i].name, args->users[i].pass);

        if(st != USERS_OK){
            fprintf(stderr, "usuario %s: %s\n", args->users[i].name, users_strerror(st));
            return false;
        }
    }
    return true;
}

/**
 * Atiende hasta que pidan terminar. Retorna false si falla el selector.
 *
 * Cierre ordenado (decisión 12): con la primera señal deja de aceptar en los dos puertos y
 * cierra los sockets pasivos, así un cliente nuevo recibe el rechazo en el acto en lugar de
 * quedar en el backlog. Las conexiones SOCKS y las sesiones de administración ya aceptadas
 * siguen hasta terminar, sin plazo global: una descarga larga termina entera. Una segunda
 * señal termina en el acto.
 */
static bool serve(fd_selector s, int *socks_fd, int *mng_fd){
    bool stopping = false;

    for(;;){
        const selector_status st = selector_select(s);

        if(st != SELECTOR_SUCCESS){
            fprintf(stderr, "selector: %s\n",
                    st == SELECTOR_IO ? strerror(errno) : selector_error(st));
            return false;
        }

        const int64_t now = clock_now_ms();
        conn_tick(now);
        mng_tick(now);
        access_log_flush();
        credentials_log_flush();

        if(stop_requests > 0 && !stopping){
            // Primero se desregistran (los módulos), después se cierran (main es el dueño).
            conn_stop_accepting();
            mng_stop_accepting();
            close(*socks_fd);
            *socks_fd = -1;
            close(*mng_fd);
            *mng_fd = -1;
            stopping = true;
        }

        if(stopping && (conn_count() + mng_count() == 0 || stop_requests > 1)){
            return true;
        }
    }
}


int main(int argc, char **argv){

    int ret = EXIT_FAILURE;
    int socks_fd = -1;
    int mng_fd = -1;
    fd_selector selector = NULL;

    struct socks5args args;
    parse_args(argc, argv, &args);

    // No se lee de la entrada estándar.
    close(STDIN_FILENO);

    // Si las signals no fueron lo suficientemente estoicas
    if(!install_signals()){
        perror("señales");
        return EXIT_FAILURE;
    }

    config_init(&args, fd_limits_init());
    metrics_init();

    /* Casos de fallos de inicializacion poco estoicos. */
    if(!users_init() || !load_users(&args)){
        goto finally;
    }

    if(!access_log_init(CONFIG_ACCESS_LOG_PATH)){
        perror(CONFIG_ACCESS_LOG_PATH);
        goto finally;
    }

    if(!credentials_log_init(CONFIG_CREDENTIALS_LOG_PATH)){
        perror(CONFIG_CREDENTIALS_LOG_PATH);
        goto finally;
    }

    struct sockaddr_storage socks_addr, mng_addr;
    char str[ADDR_STR_MAX]; /*Reserva buffer para la dirección más estoica posible*/

    /* socks_fd es el flujo del trafico real del proxy estoico */ 
    if((socks_fd = listener_open(args.socks_addr, args.socks_port, &socks_addr)) == -1){
        fprintf(stderr, "proxy %s:%hu: %s\n", args.socks_addr, args.socks_port, strerror(errno));
        goto finally;
    }

    /* mng_fd es para administrar el servidor (usuarios, metricas, etc.) */
    if((mng_fd = listener_open(args.mng_addr, args.mng_port, &mng_addr)) == -1){
        fprintf(stderr, "administración %s:%hu: %s\n", args.mng_addr, args.mng_port,
                strerror(errno));
        goto finally;
    }

    /* R-11 (opción D): sin cifrado, la administración no puede escuchar en todas las
       interfaces. Se mira la dirección ya interpretada: "0", "0::0", "::ffff:0.0.0.0"... */
    if(addr_is_unspecified((struct sockaddr *)&mng_addr)){
        fprintf(stderr, "administración %s: -L requiere una IP concreta (por ejemplo 127.0.0.1); "
                "la administración no puede escuchar en todas las interfaces\n",
                addr_to_str((struct sockaddr *)&mng_addr, str, sizeof(str)));
        goto finally;
    }

    policy_set_management((struct sockaddr *)&mng_addr);

    const struct selector_init conf = {
        .signal = SIGALRM,
        .select_timeout = { .tv_sec = CONFIG_TICK_MS / 1000 },
    };

    if(selector_init(&conf) != SELECTOR_SUCCESS || (selector = selector_new(1024)) == NULL){
        fprintf(stderr, "no se pudo crear el selector\n");
        goto finally;
    }

    // Después de selector_init(), para que los hilos hereden la máscara de señales.
    if(!resolver_init(CONFIG_RESOLVER_WORKERS, CONFIG_RESOLVER_QUEUE_MAX)){
        fprintf(stderr, "no se pudo iniciar el resolver\n");
        goto finally;
    }

    if(!conn_init(selector, socks_fd)){
        fprintf(stderr, "no se pudo registrar el proxy\n");
        goto finally;
    }

    if(!mng_init(selector, mng_fd)){
        goto finally;
    }

    /* Punto estoico alcanzado. */

    fprintf(stderr, "proxy en %s\n", addr_to_str((struct sockaddr *)&socks_addr, str, sizeof(str)));
    fprintf(stderr, "administración en %s\n",
            addr_to_str((struct sockaddr *)&mng_addr, str, sizeof(str)));

    if(serve(selector, &socks_fd, &mng_fd)){
        ret = EXIT_SUCCESS;
    }

finally:
    if(selector != NULL){
        // 1. Nadie más notifica. 2. Se cierra todo lo que usa el selector. 3. El selector.
        resolver_destroy();
        conn_stop_accepting();
        mng_stop_accepting();
        conn_destroy_all();
        mng_destroy();
        selector_destroy(selector);
        selector_close();
    }

    if(socks_fd != -1){
        close(socks_fd);
    }

    if(mng_fd != -1){
        close(mng_fd);
    }

    // Al final: el cierre de las conexiones todavía escribe en el registro.
    credentials_log_destroy();
    access_log_destroy();
    users_destroy();

    return ret;
}
