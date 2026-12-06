/**
 * mng_cmd.c - intérprete del protocolo de administración. Dueño: Mats.
 */
#include "mng_cmd.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "config.h"
#include "metrics.h"
#include "mng_proto.h"
#include "users.h"

/* ---- Salida ---------------------------------------------------------------- */

bool mng_cmd_out_append(struct mng_cmd_out *out, const char *data, size_t len){
    if(out->failed){
        return false;
    }
    if(len > MNG_CMD_OUT_MAX - out->len){
        out->failed = true;
        return false;
    }
    if(out->len + len > out->cap){
        size_t cap = out->cap == 0 ? 1024 : out->cap;
        while(cap < out->len + len){
            cap *= 2;
        }
        if(cap > MNG_CMD_OUT_MAX){
            cap = MNG_CMD_OUT_MAX;
        }
        char *grown = realloc(out->data, cap);
        if(grown == NULL){
            out->failed = true;
            return false;
        }
        out->data = grown;
        out->cap  = cap;
    }
    memcpy(out->data + out->len, data, len);
    out->len += len;
    return true;
}

void mng_cmd_out_consume(struct mng_cmd_out *out, size_t n){
    if(n >= out->len){
        out->len = 0;
        return;
    }
    memmove(out->data, out->data + n, out->len - n);
    out->len -= n;
}

void mng_cmd_out_free(struct mng_cmd_out *out){
    free(out->data);
    *out = (struct mng_cmd_out) { 0 };
}

static void out_str(struct mng_cmd_out *out, const char *s){
    mng_cmd_out_append(out, s, strlen(s));
}

/** "+OK[ texto]\r\n" */
static void reply_ok(struct mng_cmd_out *out, const char *text){
    out_str(out, MNG_OK);
    if(text != NULL){
        out_str(out, " ");
        out_str(out, text);
    }
    out_str(out, MNG_EOL);
}

void mng_cmd_error(struct mng_cmd_out *out, const char *code, const char *text){
    out_str(out, MNG_ERR " ");
    out_str(out, code);
    if(text != NULL){
        out_str(out, " ");
        out_str(out, text);
    }
    out_str(out, MNG_EOL);
}

/** línea de datos de una lista, con dot-stuffing (protocolo §2.3) */
static void data_line(struct mng_cmd_out *out, const char *line){
    if(line[0] == '.'){
        out_str(out, ".");
    }
    out_str(out, line);
    out_str(out, MNG_EOL);
}

static void end_list(struct mng_cmd_out *out){
    out_str(out, MNG_END MNG_EOL);
}

/* ---- Comandos -------------------------------------------------------------- */

/** argumentos máximos de un comando (ADDUSER y PASSWD tienen 2) */
#define ARGS_MAX 2

struct command {
    const char *name;
    /** cantidad exacta de argumentos */
    int         argc;
    /** -1: solo sin autenticar (AUTH); 0: cualquier estado; 1: solo autenticado */
    int         state;
    enum mng_cmd_result (*run)(struct mng_cmd_session *s, char **argv, struct mng_cmd_out *out);
    const char *help;
};

/** compara sin cortar en el primer byte distinto (como users_check) */
static bool same_secret(const char *a, const char *b){
    const size_t a_len = strlen(a), b_len = strlen(b);
    unsigned char diff = a_len != b_len;
    const size_t n = a_len < b_len ? a_len : b_len;
    for(size_t i = 0; i < n; i++){
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    }
    return diff == 0;
}

static enum mng_cmd_result cmd_auth(struct mng_cmd_session *s, char **argv,
                                    struct mng_cmd_out *out){
    // Se evalúan las dos siempre: el tiempo no revela cuál falló.
    const bool user_ok = same_secret(argv[0], s->admin_user);
    const bool pass_ok = same_secret(argv[1], s->admin_pass);
    if(user_ok && pass_ok){
        s->state = MNG_CMD_TRANSACTION;
        reply_ok(out, "autenticado");
        return MNG_CMD_CONTINUE;
    }
    if(++s->failures >= MNG_CMD_AUTH_ATTEMPTS){
        mng_cmd_error(out, MNG_E_AUTH_FAILED, "demasiados intentos");
        return MNG_CMD_CLOSE;
    }
    mng_cmd_error(out, MNG_E_AUTH_FAILED, "credenciales invalidas");
    return MNG_CMD_CONTINUE;
}

static void metric(struct mng_cmd_out *out, const char *name, uint64_t value){
    char line[96];
    snprintf(line, sizeof(line), "%s %" PRIu64, name, value);
    data_line(out, line);
}

static enum mng_cmd_result cmd_metrics(struct mng_cmd_session *s, char **argv,
                                       struct mng_cmd_out *out){
    (void)s;
    (void)argv;
    struct metrics_snapshot m;
    metrics_get(&m);

    reply_ok(out, NULL);
    metric(out, "conns_total", m.conns_total);
    metric(out, "conns_current", m.conns_current);
    metric(out, "conns_peak", m.conns_peak);
    metric(out, "tunnels_total", m.tunnels_total);
    metric(out, "tunnels_current", m.tunnels_current);
    metric(out, "bytes_c2o", m.bytes[DIR_C2O]);
    metric(out, "bytes_o2c", m.bytes[DIR_O2C]);
    metric(out, "auth_failed", m.auth_failed);
    for(unsigned i = 0; i < SOCKS_REPLY_COUNT; i++){
        char name[16];
        snprintf(name, sizeof(name), "replies_%02x", i);
        metric(out, name, m.replies[i]);
    }
    metric(out, "log_lost", m.log_lost);
    metric(out, "uptime_ms", m.uptime_ms);
    end_list(out);
    return MNG_CMD_CONTINUE;
}

static void visit_user(const char *name, void *ctx){
    data_line(ctx, name);
}

static enum mng_cmd_result cmd_users(struct mng_cmd_session *s, char **argv,
                                     struct mng_cmd_out *out){
    (void)s;
    (void)argv;
    char text[48];
    snprintf(text, sizeof(text), "%zu usuarios", users_count());
    reply_ok(out, text);
    users_foreach(visit_user, out);
    end_list(out);
    return MNG_CMD_CONTINUE;
}

/** responde según el resultado de una operación sobre usuarios */
static void users_reply(struct mng_cmd_out *out, enum users_status st, const char *ok_text){
    switch(st){
        // Textos propios y no users_strerror(): el protocolo es ASCII, sin tildes.
        case USERS_OK:
            reply_ok(out, ok_text);
            return;
        case USERS_EXISTS:
            mng_cmd_error(out, MNG_E_USER_EXISTS, "el usuario ya existe");
            return;
        case USERS_NOT_FOUND:
            mng_cmd_error(out, MNG_E_USER_NOT_FOUND, "el usuario no existe");
            return;
        case USERS_INVALID:
            mng_cmd_error(out, MNG_E_USER_INVALID, "nombre o clave invalidos");
            return;
        case USERS_NO_MEMORY:
            mng_cmd_error(out, MNG_E_NO_MEMORY, "sin memoria");
            return;
    }
    mng_cmd_error(out, MNG_E_NO_MEMORY, "error desconocido");
}

static enum mng_cmd_result cmd_adduser(struct mng_cmd_session *s, char **argv,
                                       struct mng_cmd_out *out){
    (void)s;
    users_reply(out, users_add(argv[0], argv[1]), "usuario agregado");
    return MNG_CMD_CONTINUE;
}

static enum mng_cmd_result cmd_deluser(struct mng_cmd_session *s, char **argv,
                                       struct mng_cmd_out *out){
    (void)s;
    users_reply(out, users_remove(argv[0]), "usuario borrado");
    return MNG_CMD_CONTINUE;
}

static enum mng_cmd_result cmd_passwd(struct mng_cmd_session *s, char **argv,
                                      struct mng_cmd_out *out){
    (void)s;
    users_reply(out, users_set_password(argv[0], argv[1]), "clave cambiada");
    return MNG_CMD_CONTINUE;
}

static void visit_option(const char *name, const char *value, void *ctx){
    char line[MNG_LINE_MAX];
    snprintf(line, sizeof(line), "%s %s", name, value);
    data_line(ctx, line);
}

static enum mng_cmd_result cmd_config(struct mng_cmd_session *s, char **argv,
                                      struct mng_cmd_out *out){
    (void)s;
    (void)argv;
    reply_ok(out, NULL);
    config_foreach(visit_option, out);
    end_list(out);
    return MNG_CMD_CONTINUE;
}

static enum mng_cmd_result cmd_set(struct mng_cmd_session *s, char **argv, struct mng_cmd_out *out){
    (void)s;
    switch(config_set(argv[0], argv[1])){
        case CONFIG_OK:
            reply_ok(out, NULL);
            break;
        case CONFIG_UNKNOWN:
            mng_cmd_error(out, MNG_E_UNKNOWN_OPTION, "la opcion no existe");
            break;
        case CONFIG_INVALID:
            mng_cmd_error(out, MNG_E_INVALID_VALUE, "no se entiende el valor");
            break;
        case CONFIG_OUT_OF_RANGE:
            mng_cmd_error(out, MNG_E_OUT_OF_RANGE, "fuera de los limites permitidos");
            break;
    }
    return MNG_CMD_CONTINUE;
}

static enum mng_cmd_result cmd_help(struct mng_cmd_session *s, char **argv,
                                    struct mng_cmd_out *out);

static enum mng_cmd_result cmd_quit(struct mng_cmd_session *s, char **argv,
                                    struct mng_cmd_out *out){
    (void)s;
    (void)argv;
    reply_ok(out, "chau");
    return MNG_CMD_CLOSE;
}

static const struct command commands[] = {
    { MNG_CMD_AUTH,    2, -1, cmd_auth,    MNG_CMD_AUTH " <usuario> <clave>" },
    { MNG_CMD_METRICS, 0,  1, cmd_metrics, MNG_CMD_METRICS },
    { MNG_CMD_USERS,   0,  1, cmd_users,   MNG_CMD_USERS },
    { MNG_CMD_ADDUSER, 2,  1, cmd_adduser, MNG_CMD_ADDUSER " <usuario> <clave>" },
    { MNG_CMD_DELUSER, 1,  1, cmd_deluser, MNG_CMD_DELUSER " <usuario>" },
    { MNG_CMD_PASSWD,  2,  1, cmd_passwd,  MNG_CMD_PASSWD " <usuario> <clave>" },
    { MNG_CMD_CONFIG,  0,  1, cmd_config,  MNG_CMD_CONFIG },
    { MNG_CMD_SET,     2,  1, cmd_set,     MNG_CMD_SET " <opcion> <valor>" },
    { MNG_CMD_HELP,    0,  0, cmd_help,    MNG_CMD_HELP },
    { MNG_CMD_QUIT,    0,  0, cmd_quit,    MNG_CMD_QUIT },
};

#define N_COMMANDS (sizeof(commands) / sizeof(commands[0]))

static enum mng_cmd_result cmd_help(struct mng_cmd_session *s, char **argv,
                                    struct mng_cmd_out *out){
    (void)s;
    (void)argv;
    reply_ok(out, "comandos");
    for(size_t i = 0; i < N_COMMANDS; i++){
        data_line(out, commands[i].help);
    }
    end_list(out);
    return MNG_CMD_CONTINUE;
}

/* ---- Entrada --------------------------------------------------------------- */

void mng_cmd_session_init(struct mng_cmd_session *s, const char *admin_user,
                          const char *admin_pass){
    *s = (struct mng_cmd_session) {
        .state      = MNG_CMD_AUTHORIZATION,
        .admin_user = admin_user,
        .admin_pass = admin_pass,
    };
}

void mng_cmd_greeting(struct mng_cmd_out *out){
    reply_ok(out, MNG_GREETING_NAME " " MNG_PROTO_VERSION);
}

/** separa por espacios. Retorna la cantidad de palabras, o -1 si hay de más */
static int tokenize(char *line, char *words[], int max){
    int n = 0;
    char *p = line;
    for(;;){
        while(*p == ' '){
            p++;
        }
        if(*p == '\0'){
            return n;
        }
        if(n == max){
            return -1;
        }
        words[n++] = p;
        while(*p != ' ' && *p != '\0'){
            p++;
        }
        if(*p == ' '){
            *p++ = '\0';
        }
    }
}

static enum mng_cmd_result finish(enum mng_cmd_result r, const struct mng_cmd_out *out){
    // Sin memoria para la respuesta no se puede seguir: el cliente quedaría desfasado.
    return out->failed ? MNG_CMD_CLOSE : r;
}

enum mng_cmd_result mng_cmd_execute(struct mng_cmd_session *s, const char *line, size_t len,
                                    struct mng_cmd_out *out){
    char buf[MNG_LINE_MAX];

    if(len >= sizeof(buf)){
        mng_cmd_error(out, MNG_E_LINE_TOO_LONG, "la linea supera los 1024 bytes");
        return finish(MNG_CMD_CONTINUE, out);
    }
    for(size_t i = 0; i < len; i++){
        const unsigned char c = (unsigned char)line[i];
        if(c < 0x20 || c > 0x7E){
            mng_cmd_error(out, MNG_E_SYNTAX, "caracteres no imprimibles");
            return finish(MNG_CMD_CONTINUE, out);
        }
    }
    memcpy(buf, line, len);
    buf[len] = '\0';

    char *words[1 + ARGS_MAX];
    const int n = tokenize(buf, words, 1 + ARGS_MAX);
    if(n == 0){
        mng_cmd_error(out, MNG_E_SYNTAX, "linea vacia");
        return finish(MNG_CMD_CONTINUE, out);
    }

    const struct command *cmd = NULL;
    for(size_t i = 0; i < N_COMMANDS && cmd == NULL; i++){
        if(strcasecmp(words[0], commands[i].name) == 0){
            cmd = &commands[i];
        }
    }
    if(cmd == NULL){
        mng_cmd_error(out, MNG_E_UNKNOWN_COMMAND, "comando desconocido");
        return finish(MNG_CMD_CONTINUE, out);
    }
    if(cmd->state == 1 && s->state != MNG_CMD_TRANSACTION){
        mng_cmd_error(out, MNG_E_AUTH_REQUIRED, "autenticarse con AUTH");
        return finish(MNG_CMD_CONTINUE, out);
    }
    if(cmd->state == -1 && s->state != MNG_CMD_AUTHORIZATION){
        mng_cmd_error(out, MNG_E_BAD_STATE, "ya autenticado");
        return finish(MNG_CMD_CONTINUE, out);
    }
    if(n - 1 != cmd->argc){
        mng_cmd_error(out, MNG_E_SYNTAX, cmd->help);
        return finish(MNG_CMD_CONTINUE, out);
    }
    return finish(cmd->run(s, words + 1, out), out);
}
