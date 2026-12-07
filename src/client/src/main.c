/**
 * main.c - cliente de administración. Dueño: Mats.
 *
 * Ejecuta un subcomando por invocación (decisión 8): valida los operandos, abre la sesión
 * (saludo y AUTH con las credenciales del entorno), envía el comando que corresponde, lee la
 * respuesta completa y la muestra en un formato pensado para el usuario. El usuario nunca
 * escribe el protocolo (docs/protocolo-mng.txt).
 *
 * Plazo: 10 s en total para toda la sesión. Una vez que llega la respuesta completa del
 * comando, el código de salida queda fijado: si después falla el QUIT, se conserva.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "client_args.h"
#include "mng_conn.h"
#include "mng_proto.h"

/** plazo de la sesión entera, desde que arranca el programa */
#define CLIENT_TIMEOUT_MS 10000

/** largo máximo de las credenciales del administrador (como en el servidor) */
#define ADMIN_STR_MAX 255

/** texto en castellano de cada código de error del protocolo (§5) */
static const struct {
    const char *code;
    const char *text;
} error_texts[] = {
    { MNG_E_SYNTAX,          "sintaxis inválida" },
    { MNG_E_UNKNOWN_COMMAND, "comando desconocido" },
    { MNG_E_AUTH_REQUIRED,   "hace falta autenticarse" },
    { MNG_E_AUTH_FAILED,     "credenciales de administración rechazadas" },
    { MNG_E_BAD_STATE,       "comando no permitido en este estado" },
    { MNG_E_LINE_TOO_LONG,   "línea demasiado larga" },
    { MNG_E_USER_EXISTS,     "el usuario ya existe" },
    { MNG_E_USER_NOT_FOUND,  "el usuario no existe" },
    { MNG_E_USER_INVALID,    "usuario o clave inválidos (de 1 a 255 imprimibles, sin ':')" },
    { MNG_E_NO_MEMORY,       "el servidor no tiene memoria" },
    { MNG_E_UNKNOWN_OPTION,  "la opción no existe" },
    { MNG_E_INVALID_VALUE,   "valor inválido" },
    { MNG_E_OUT_OF_RANGE,    "valor fuera de rango" },
    { MNG_E_BUSY,            "el servidor alcanzó el máximo de sesiones" },
    { MNG_E_TIMEOUT,         "venció el plazo del servidor" },
};

/** métricas que conoce este cliente (protocolo §4.2); las demás se ignoran */
static const char *known_metrics[] = {
    "conns_total", "conns_current", "conns_peak", "tunnels_total", "tunnels_current",
    "bytes_c2o", "bytes_o2c", "auth_failed", "log_lost", "uptime_ms",
};

/** respuesta de una lista: las líneas de datos, ya sin dot-stuffing */
struct list {
    char  *data;
    size_t len;
    size_t cap;
};

static bool list_add(struct list *l, const char *line){
    const size_t n = strlen(line);
    if(l->len + n + 2 > l->cap){
        size_t cap = l->cap == 0 ? 4096 : l->cap * 2;
        while(cap < l->len + n + 2){
            cap *= 2;
        }
        char *p = realloc(l->data, cap);
        if(p == NULL){
            return false;
        }
        l->data = p;
        l->cap  = cap;
    }
    memcpy(l->data + l->len, line, n);
    l->len += n;
    l->data[l->len++] = '\n';
    l->data[l->len]   = '\0';
    return true;
}

/* ---- Errores ---------------------------------------------------------------- */

/** largo máximo de un código de error del protocolo */
#define CODE_MAX 31

enum reply {
    /** "+OK" o "+OK texto" */
    REPLY_OK,
    /** "-ERR CÓDIGO" o "-ERR CÓDIGO texto", con CÓDIGO de A-Z y "_" */
    REPLY_ERR,
    /** cualquier otra cosa ("+OKAY", "-ERR" sin código...): no confirma nada */
    REPLY_INVALID,
};

/**
 * Clasifica una línea de estado (protocolo §2.3 y §5). Los tokens tienen que estar completos:
 * "+OKAY" no es "+OK", y "-ERR" sin código no es un error del protocolo. Con REPLY_ERR deja el
 * código en `code` (CODE_MAX + 1 bytes).
 */
static enum reply classify(const char *line, char *code){
    const size_t ok = strlen(MNG_OK);
    if(strncmp(line, MNG_OK, ok) == 0 && (line[ok] == '\0' || line[ok] == ' ')){
        return REPLY_OK;
    }
    const size_t err = strlen(MNG_ERR);
    if(strncmp(line, MNG_ERR, err) != 0 || line[err] != ' '){
        return REPLY_INVALID;
    }
    const char *p = line + err + 1;
    size_t n = 0;
    while((p[n] >= 'A' && p[n] <= 'Z') || p[n] == '_'){
        n++;
    }
    if(n == 0 || n > CODE_MAX || (p[n] != '\0' && p[n] != ' ')){
        return REPLY_INVALID;
    }
    memcpy(code, p, n);
    code[n] = '\0';
    return REPLY_ERR;
}

static const char *err_text(const char *code, const char *line){
    for(size_t i = 0; i < sizeof(error_texts) / sizeof(error_texts[0]); i++){
        if(strcmp(error_texts[i].code, code) == 0){
            return error_texts[i].text;
        }
    }
    return line;    // código que este cliente no conoce: el texto del servidor
}

/** solo dígitos decimales, al menos uno: un valor de METRICS (protocolo §4.2) */
static bool decimal(const char *s){
    if(*s == '\0'){
        return false;
    }
    for(; *s != '\0'; s++){
        if(*s < '0' || *s > '9'){
            return false;
        }
    }
    return true;
}

/** termina la sesión fallida: mensaje por stderr y código 3 */
static int session_failed(struct mng_conn *c, const char *stage, const char *why,
                          bool unconfirmed){
    fprintf(stderr, "Error: %s: %s.%s\n", stage, why,
            unconfirmed ? " El resultado quedó sin confirmar." : "");
    mng_conn_close(c);
    return CLIENT_EXIT_SESSION;
}

/* ---- Credenciales -------------------------------------------------------------- */

/** 1 a 255 bytes entre 0x21 y 0x7E, como las valida el servidor (mng.c) */
static bool valid_credential(const char *s){
    return client_args_valid_token(s) && strlen(s) <= ADMIN_STR_MAX;
}

/* ---- Salida --------------------------------------------------------------------- */

static bool known_metric(const char *name, size_t len){
    for(size_t i = 0; i < sizeof(known_metrics) / sizeof(known_metrics[0]); i++){
        if(strlen(known_metrics[i]) == len && strncmp(known_metrics[i], name, len) == 0){
            return true;
        }
    }
    // replies_XX: una por código de respuesta SOCKS, en hexadecimal
    return len == 10 && strncmp(name, "replies_", 8) == 0
        && strchr("0123456789abcdef", name[8]) != NULL && name[8] != '\0'
        && strchr("0123456789abcdef", name[9]) != NULL && name[9] != '\0';
}

/**
 * Una línea de datos ya sin dot-stuffing. users: un nombre (un token). metrics: "nombre valor";
 * si el nombre es conocido, el valor tiene que ser decimal (las desconocidas se ignoran).
 * config: "nombre valor", dos tokens.
 */
static bool valid_data(const struct client_args *a, const char *data){
    if(strcmp(a->cmd->keyword, MNG_CMD_USERS) == 0){
        return client_args_valid_token(data);
    }
    const char *sp = strchr(data, ' ');
    if(sp == NULL || sp == data){
        return false;
    }
    if(strcmp(a->cmd->keyword, MNG_CMD_METRICS) == 0){
        return !known_metric(data, (size_t)(sp - data)) || decimal(sp + 1);
    }
    return client_args_valid_token(sp + 1) && strchr(sp + 1, ' ') == NULL;
}

/** metrics: solo las métricas conocidas, como "clave valor"; config: todas las claves */
static void print_list(const struct client_args *a, const struct list *l){
    if(l->data == NULL){
        return;
    }
    const bool metrics = strcmp(a->cmd->keyword, MNG_CMD_METRICS) == 0;
    for(const char *line = l->data; *line != '\0';){
        const char *end = strchr(line, '\n');
        const size_t len = (size_t)(end - line);
        if(!metrics || known_metric(line, strcspn(line, " \n"))){
            fwrite(line, 1, len + 1, stdout);
        }
        line = end + 1;
    }
}

static void print_done(const struct client_args *a){
    const char *k = a->cmd->keyword;
    char **o = a->operands;
    if(strcmp(k, MNG_CMD_ADDUSER) == 0){
        printf("Usuario %s agregado.\n", o[0]);
    }else if(strcmp(k, MNG_CMD_DELUSER) == 0){
        printf("Usuario %s borrado.\n", o[0]);
    }else if(strcmp(k, MNG_CMD_PASSWD) == 0){
        printf("Clave de %s cambiada.\n", o[0]);
    }else if(strcmp(k, MNG_CMD_SET) == 0){
        printf("%s = %s.\n", o[0], o[1]);
    }
}

/* ---- Sesión ---------------------------------------------------------------------- */

int main(int argc, char **argv){
    const int64_t deadline = mng_conn_now_ms() + CLIENT_TIMEOUT_MS;
    struct client_args a;
    client_args_parse(argc, argv, &a);

    const char *user = getenv(MNG_ENV_USER);
    const char *pass = getenv(MNG_ENV_PASS);
    if(user == NULL || pass == NULL){
        fprintf(stderr, "Error: faltan las credenciales del administrador: definir %s y %s.\n",
                MNG_ENV_USER, MNG_ENV_PASS);
        return CLIENT_EXIT_SESSION;
    }
    if(!valid_credential(user) || !valid_credential(pass)){
        fprintf(stderr, "Error: %s y %s deben tener de 1 a %d caracteres imprimibles, sin "
                "espacios.\n", MNG_ENV_USER, MNG_ENV_PASS, ADMIN_STR_MAX);
        return CLIENT_EXIT_SESSION;
    }

    // La línea del comando, ya validada (client_args.c): entra en MNG_LINE_MAX con su CRLF.
    char cmd[MNG_LINE_MAX];
    size_t len = (size_t)snprintf(cmd, sizeof(cmd), "%s", a.cmd->keyword);
    for(int i = 0; i < a.cmd->nargs; i++){
        len += (size_t)snprintf(cmd + len, sizeof(cmd) - len, " %s", a.operands[i]);
    }

    struct mng_conn c;
    char line[MNG_LINE_MAX];
    enum mng_conn_status st = mng_conn_open(&c, a.addr, a.port, deadline);
    if(st != MNG_CONN_OK){
        char where[96];
        snprintf(where, sizeof(where), "no se pudo conectar a %s puerto %u", a.addr,
                 (unsigned)a.port);
        return session_failed(&c, where, mng_conn_strerror(&c, st), false);
    }

    // Saludo: "+OK SOCKS5-ADMIN 1". Un -ERR (BUSY) también es una sesión que no se abrió.
    st = mng_conn_read_line(&c, line, sizeof(line));
    if(st != MNG_CONN_OK){
        return session_failed(&c, "saludo", mng_conn_strerror(&c, st), false);
    }
    char code[CODE_MAX + 1] = "";
    if(strcmp(line, MNG_OK " " MNG_GREETING_NAME " " MNG_PROTO_VERSION) != 0){
        if(classify(line, code) == REPLY_ERR){
            fprintf(stderr, "Error: saludo: %s (%s).\n", err_text(code, line), code);
        }else{
            fprintf(stderr, "Error: saludo inesperado: %s\n", line);
        }
        mng_conn_close(&c);
        return CLIENT_EXIT_SESSION;
    }

    // AUTH con las credenciales del entorno. Un -ERR acá es una sesión que no se abrió: 3.
    char auth[MNG_LINE_MAX];
    snprintf(auth, sizeof(auth), MNG_CMD_AUTH " %s %s", user, pass);
    st = mng_conn_send_line(&c, auth);
    if(st == MNG_CONN_OK){
        st = mng_conn_read_line(&c, line, sizeof(line));
    }
    if(st != MNG_CONN_OK){
        return session_failed(&c, "autenticación", mng_conn_strerror(&c, st), false);
    }
    switch(classify(line, code)){
        case REPLY_OK:
            break;
        case REPLY_ERR:
            fprintf(stderr, "Error: autenticación: %s (%s).\n", err_text(code, line), code);
            mng_conn_close(&c);
            return CLIENT_EXIT_SESSION;
        case REPLY_INVALID:
            return session_failed(&c, "autenticación", "respuesta mal formada", false);
    }

    // El comando. Hasta que llega su respuesta completa, un corte deja el resultado sin
    // confirmar si el subcomando cambiaba algo.
    const bool unconfirmed = a.cmd->modifies;
    st = mng_conn_send_line(&c, cmd);
    if(st == MNG_CONN_OK){
        st = mng_conn_read_line(&c, line, sizeof(line));
    }
    if(st != MNG_CONN_OK){
        return session_failed(&c, a.cmd->name, mng_conn_strerror(&c, st), unconfirmed);
    }

    int result;
    struct list l = { 0 };
    const enum reply reply = classify(line, code);
    if(reply == REPLY_ERR){
        if(strcmp(code, MNG_E_BUSY) == 0 || strcmp(code, MNG_E_TIMEOUT) == 0){
            // Avisos de cierre del servidor, no una respuesta al comando.
            char why[128];
            snprintf(why, sizeof(why), "%s (%s)", err_text(code, line), code);
            return session_failed(&c, a.cmd->name, why, unconfirmed);
        }
        fprintf(stderr, "Error: %s (%s)\n", err_text(code, line), code);
        result = CLIENT_EXIT_REFUSED;
    }else if(reply == REPLY_OK){
        if(a.cmd->list){
            // La lista está completa solo cuando llega el punto final.
            for(;;){
                st = mng_conn_read_line(&c, line, sizeof(line));
                if(st != MNG_CONN_OK){
                    free(l.data);
                    return session_failed(&c, a.cmd->name, mng_conn_strerror(&c, st), false);
                }
                if(strcmp(line, MNG_END) == 0){
                    break;
                }
                // dot-stuffing (protocolo §2.3): una línea de datos que empieza con "." llega
                // con otro "." adelante, que se quita. Un "." solo al principio no es válido.
                if(line[0] == '.' && line[1] != '.'){
                    free(l.data);
                    return session_failed(&c, a.cmd->name, "respuesta mal formada", false);
                }
                const char *data = line[0] == '.' ? line + 1 : line;
                if(!valid_data(&a, data)){
                    free(l.data);
                    return session_failed(&c, a.cmd->name, "respuesta mal formada", false);
                }
                if(!list_add(&l, data)){
                    free(l.data);
                    return session_failed(&c, a.cmd->name, "sin memoria", false);
                }
            }
        }
        result = CLIENT_EXIT_OK;
    }else{
        return session_failed(&c, a.cmd->name, "respuesta mal formada", unconfirmed);
    }

    // Resultado fijado: el QUIT es de cortesía. Si falla, se cierra igual y el código queda.
    if(mng_conn_send_line(&c, MNG_CMD_QUIT) == MNG_CONN_OK){
        (void)mng_conn_read_line(&c, line, sizeof(line));
    }
    mng_conn_close(&c);

    if(result == CLIENT_EXIT_OK){
        if(a.cmd->list){
            print_list(&a, &l);
        }else{
            print_done(&a);
        }
    }
    free(l.data);
    return result;
}
