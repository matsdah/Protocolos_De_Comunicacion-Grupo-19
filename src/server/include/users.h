#ifndef USERS_H
#define USERS_H

#include <stdbool.h>
#include <stddef.h>

/**
 * users.h - usuarios del proxy (decisiones 7 y 18). Dueño: Mats.
 *
 * Lo usan handshake.c (Tony), main.c (Santi) y mng (Mats).
 *
 * Están solo en memoria y se usan solo desde el hilo principal: no hay locks.
 *
 * Nadie guarda punteros a datos de este módulo. Cada conexión copia el nombre, por
 * lo que borrar un usuario no afecta a sus conexiones abiertas.
 *
 * No definir acá un `struct users`: ese nombre ya lo usa args.h (cátedra).
 */

/** largo máximo de nombre y contraseña, sin el terminador */
#define USERS_STR_MAX 255

enum users_status {
    USERS_OK,
    /** ya existe */
    USERS_EXISTS,
    /** no existe */
    USERS_NOT_FOUND,
    /** vacío, muy largo, con espacios, con ':' o con algo que no sea ASCII imprimible */
    USERS_INVALID,
    USERS_NO_MEMORY,
};

bool users_init(void);
void users_destroy(void);

/** agrega un usuario. Copia los textos */
enum users_status users_add(const char *name, const char *pass);
enum users_status users_remove(const char *name);
enum users_status users_set_password(const char *name, const char *pass);

/**
 * Valida credenciales. Recibe el largo porque llegan de la red y pueden contener un
 * byte cero: comparando como texto, "admin\0x" pasaría por "admin".
 */
bool users_check(const char *name, size_t name_len, const char *pass, size_t pass_len);

/**
 * Compara dos secretos sin cortar en el primer byte distinto, para no revelar por el tiempo de
 * respuesta cuántos son correctos. Recibe los largos: pueden tener bytes cero. La usan
 * users_check y mng_cmd.c (credenciales del administrador).
 */
bool users_secret_equal(const char *a, size_t a_len, const char *b, size_t b_len);

size_t users_count(void);

/** recorre los nombres. El callback no puede agregar ni borrar usuarios */
typedef void (*users_visitor)(const char *name, void *ctx);
void users_foreach(users_visitor visit, void *ctx);

/** descripción para mostrar al administrador */
const char *users_strerror(enum users_status status);

#endif
