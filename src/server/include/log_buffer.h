#ifndef LOG_BUFFER_H
#define LOG_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

/**
 * log_buffer.h - registro en archivo con buffer en memoria. Dueño: Mats.
 *
 * Lo usa access_log.c. Las líneas se acumulan en memoria y se
 * vuelcan una vez por vuelta del loop (decisión 17): así escribir un registro no
 * hace una llamada al sistema por evento.
 *
 * Solo se usa desde el hilo principal. Escribir nunca falla para quien llama: si el
 * disco falla, las líneas descartadas se cuentan con metrics_log_lost().
 *
 * Limitación: si el disco falla a mitad de una línea (disco lleno), queda media
 * línea en el archivo y la siguiente que se escriba se pega a ella.
 */

/** tamaño del buffer en memoria de cada registro */
#define LOG_BUFFER_SIZE (1024 * 1024)

/** largo máximo de una línea armada por access_log */
#define LOG_LINE_MAX 4096

/** espacio para "2026-11-30T21:15:04.123Z" y el terminador */
#define LOG_TIMESTAMP_MAX 32

struct log_buffer {
    int    fd;
    char  *data;
    size_t len;
};

/**
 * Abre `path` para agregar al final, creándolo con `mode` si no existe. Con
 * `enforce_mode` también aplica `mode` a un archivo existente (para un registro con
 * datos sensibles, que debe quedar con esos permisos aunque ya existiera). Retorna
 * false con errno si falla.
 */
bool log_buffer_open(struct log_buffer *lb, const char *path, mode_t mode, bool enforce_mode);

/** vuelca lo pendiente, cierra y libera. Tolera un registro que no se abrió */
void log_buffer_close(struct log_buffer *lb);

/**
 * Agrega una línea completa, incluido su '\n'. Si no entra, vuelca antes; si sigue
 * sin entrar (el disco no avanza), la descarta y la cuenta como perdida.
 */
void log_buffer_append(struct log_buffer *lb, const char *line, size_t len);

/**
 * Escribe lo que pueda. Tolera escrituras parciales: lo que no se escribió queda
 * para la próxima. Si falla el disco descarta el buffer y cuenta las líneas.
 */
void log_buffer_flush(struct log_buffer *lb);

/**
 * Copia `src` en `dst` escapando como `\xHH` todo byte fuera de 0x21-0x7E y la
 * barra invertida: un nombre con un salto de línea o un TAB no puede inventar
 * líneas ni columnas. Con `src` NULL escribe "-". Nunca corta un escape a la mitad.
 * Retorna los bytes escritos, sin el terminador.
 */
size_t log_buffer_escape(char *dst, size_t size, const char *src);

/** como log_buffer_escape(), pero recorre `len` bytes: un cero en el medio sale `\x00` (R-29) */
size_t log_buffer_escape_len(char *dst, size_t size, const char *src, size_t len);

/** fecha actual en UTC, ISO 8601 con milisegundos. Retorna los bytes escritos */
size_t log_buffer_timestamp(char *dst, size_t size);

/* ---- Armado de una línea --------------------------------------------------- */

/** línea en armado. Si algo no entra se trunca: nunca se escribe fuera */
struct log_buffer_line {
    char   buf[LOG_LINE_MAX];
    size_t len;
};

/** agrega texto con formato printf */
void log_buffer_put(struct log_buffer_line *l, const char *fmt, ...);

/** agrega `s` escapado con log_buffer_escape() */
void log_buffer_put_escaped(struct log_buffer_line *l, const char *s);

/** agrega `len` bytes de `s` escapados con log_buffer_escape_len() */
void log_buffer_put_escaped_len(struct log_buffer_line *l, const char *s, size_t len);

/** agrega la línea al registro, garantizando que termine en '\n' aunque se haya truncado */
void log_buffer_append_line(struct log_buffer *lb, struct log_buffer_line *l);

#endif
