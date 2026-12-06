/**
 * users.c - usuarios del proxy. Dueño: Mats.
 */
#include "users.h"

#include <stdlib.h>
#include <string.h>

/**
 * Arreglo dinámico con copias de nombre y contraseña. La búsqueda es lineal: alcanza
 * para las decenas de usuarios que se esperan y mantiene el orden de alta en USERS.
 */
struct user {
    char *name;
    char *pass;
};

static struct user *users;
static size_t       count;
static size_t       capacity;

/** 1 a USERS_STR_MAX bytes entre 0x21 y 0x7E, sin ':' (args.c separa ahí) */
static bool
valid_str(const char *s) {
    if(s == NULL) {
        return false;
    }
    const size_t len = strlen(s);
    if(len == 0 || len > USERS_STR_MAX) {
        return false;
    }
    for(size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)s[i];
        if(c < 0x21 || c > 0x7E || c == ':') {
            return false;
        }
    }
    return true;
}

static char *
copy_str(const char *s) {
    const size_t size = strlen(s) + 1;
    char *ret = malloc(size);
    if(ret != NULL) {
        memcpy(ret, s, size);
    }
    return ret;
}

/** índice del usuario, o `count` si no existe */
static size_t
find(const char *name, size_t name_len) {
    for(size_t i = 0; i < count; i++) {
        if(strlen(users[i].name) == name_len && memcmp(users[i].name, name, name_len) == 0) {
            return i;
        }
    }
    return count;
}

/**
 * Compara sin cortar en el primer byte distinto, para no revelar por el tiempo de
 * respuesta cuántos caracteres de la contraseña son correctos.
 */
static bool
same_secret(const char *a, size_t a_len, const char *b, size_t b_len) {
    unsigned char diff = a_len != b_len;
    const size_t n = a_len < b_len ? a_len : b_len;
    for(size_t i = 0; i < n; i++) {
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    }
    return diff == 0;
}

bool
users_init(void) {
    users    = NULL;
    count    = 0;
    capacity = 0;
    return true;
}

void
users_destroy(void) {
    for(size_t i = 0; i < count; i++) {
        free(users[i].name);
        free(users[i].pass);
    }
    free(users);
    users    = NULL;
    count    = 0;
    capacity = 0;
}

enum users_status
users_add(const char *name, const char *pass) {
    if(!valid_str(name) || !valid_str(pass)) {
        return USERS_INVALID;
    }
    if(find(name, strlen(name)) != count) {
        return USERS_EXISTS;
    }
    if(count == capacity) {
        const size_t new_capacity = capacity == 0 ? 8 : capacity * 2;
        struct user *grown = realloc(users, new_capacity * sizeof(*grown));
        if(grown == NULL) {
            return USERS_NO_MEMORY;
        }
        users    = grown;
        capacity = new_capacity;
    }

    char *name_copy = copy_str(name);
    char *pass_copy = copy_str(pass);
    if(name_copy == NULL || pass_copy == NULL) {
        free(name_copy);
        free(pass_copy);
        return USERS_NO_MEMORY;
    }
    users[count++] = (struct user) { .name = name_copy, .pass = pass_copy };
    return USERS_OK;
}

enum users_status
users_remove(const char *name) {
    if(name == NULL) {
        return USERS_NOT_FOUND;
    }
    const size_t i = find(name, strlen(name));
    if(i == count) {
        return USERS_NOT_FOUND;
    }
    free(users[i].name);
    free(users[i].pass);
    // Se corre el resto para conservar el orden de alta.
    memmove(&users[i], &users[i + 1], (count - i - 1) * sizeof(*users));
    count--;
    return USERS_OK;
}

enum users_status
users_set_password(const char *name, const char *pass) {
    if(name == NULL) {
        return USERS_NOT_FOUND;
    }
    const size_t i = find(name, strlen(name));
    if(i == count) {
        return USERS_NOT_FOUND;
    }
    if(!valid_str(pass)) {
        return USERS_INVALID;
    }
    char *pass_copy = copy_str(pass);
    if(pass_copy == NULL) {
        return USERS_NO_MEMORY;
    }
    free(users[i].pass);
    users[i].pass = pass_copy;
    return USERS_OK;
}

bool
users_check(const char *name, size_t name_len, const char *pass, size_t pass_len) {
    if(name == NULL || pass == NULL) {
        return false;
    }
    const size_t i = find(name, name_len);
    if(i == count) {
        return false;
    }
    return same_secret(users[i].pass, strlen(users[i].pass), pass, pass_len);
}

size_t
users_count(void) {
    return count;
}

void
users_foreach(users_visitor visit, void *ctx) {
    for(size_t i = 0; i < count; i++) {
        visit(users[i].name, ctx);
    }
}

const char *
users_strerror(enum users_status status) {
    switch(status) {
        case USERS_OK:        return "ok";
        case USERS_EXISTS:    return "el usuario ya existe";
        case USERS_NOT_FOUND: return "el usuario no existe";
        case USERS_INVALID:   return "nombre o contraseña inválidos";
        case USERS_NO_MEMORY: return "sin memoria";
    }
    return "error desconocido";
}
