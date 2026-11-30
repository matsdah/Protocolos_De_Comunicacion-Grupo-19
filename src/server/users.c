#include "users.h"

#include <string.h>

/* STUB(Mats): solo existe test:test. */

static const char NAME[] = "test";
static const char PASS[] = "test";

bool
users_init(void) {
    return true;
}

void
users_destroy(void) {
}

enum users_status
users_add(const char *name, const char *pass) {
    (void)name;
    (void)pass;
    return USERS_OK;
}

enum users_status
users_remove(const char *name) {
    (void)name;
    return USERS_NOT_FOUND;
}

enum users_status
users_set_password(const char *name, const char *pass) {
    (void)name;
    (void)pass;
    return USERS_NOT_FOUND;
}

bool
users_check(const char *name, size_t name_len, const char *pass, size_t pass_len) {
    return name_len == sizeof(NAME) - 1 && memcmp(name, NAME, name_len) == 0
        && pass_len == sizeof(PASS) - 1 && memcmp(pass, PASS, pass_len) == 0;
}

size_t
users_count(void) {
    return 1;
}

void
users_foreach(users_visitor visit, void *ctx) {
    visit(NAME, ctx);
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
