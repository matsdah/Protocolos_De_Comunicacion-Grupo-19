/**
 * log_buffer.c - registro en archivo con buffer en memoria. Dueño: Mats.
 */
#include "log_buffer.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "metrics.h"

bool log_buffer_open(struct log_buffer *lb, const char *path, mode_t mode, bool enforce_mode){
    *lb = (struct log_buffer) { .fd = -1 };

    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, mode);
    if(fd == -1){
        return false;
    }
    if(enforce_mode && fchmod(fd, mode) == -1){
        const int err = errno;
        close(fd);
        errno = err;
        return false;
    }
    char *data = malloc(LOG_BUFFER_SIZE);
    if(data == NULL){
        close(fd);
        errno = ENOMEM;
        return false;
    }
    *lb = (struct log_buffer) { .fd = fd, .data = data };
    return true;
}

void log_buffer_close(struct log_buffer *lb){
    if(lb->fd != -1){
        log_buffer_flush(lb);
        close(lb->fd);
    }
    free(lb->data);
    *lb = (struct log_buffer) { .fd = -1 };
}

static uint64_t count_lines(const char *data, size_t len){
    uint64_t n = 0;
    for(size_t i = 0; i < len; i++){
        n += data[i] == '\n';
    }
    return n;
}

void log_buffer_flush(struct log_buffer *lb){
    if(lb->fd == -1 || lb->len == 0){
        return;
    }
    size_t done = 0;
    while(done < lb->len){
        const ssize_t n = write(lb->fd, lb->data + done, lb->len - done);
        if(n > 0){
            done += (size_t)n;
        }else if(n == -1 && errno == EINTR){
            continue;
        }else if(n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)){
            break;
        }else{
            // El disco falló (o no avanza): lo pendiente se pierde, pero se cuenta.
            metrics_log_lost(count_lines(lb->data + done, lb->len - done));
            done = lb->len;
        }
    }
    memmove(lb->data, lb->data + done, lb->len - done);
    lb->len -= done;
}

void log_buffer_append(struct log_buffer *lb, const char *line, size_t len){
    if(lb->data == NULL || len > LOG_BUFFER_SIZE){
        metrics_log_lost(1);
        return;
    }
    if(LOG_BUFFER_SIZE - lb->len < len){
        log_buffer_flush(lb);
        if(LOG_BUFFER_SIZE - lb->len < len){
            metrics_log_lost(1);
            return;
        }
    }
    memcpy(lb->data + lb->len, line, len);
    lb->len += len;
}

size_t log_buffer_escape(char *dst, size_t size, const char *src){
    if(src == NULL){
        src = "-";
    }
    return log_buffer_escape_len(dst, size, src, strlen(src));
}

size_t log_buffer_escape_len(char *dst, size_t size, const char *src, size_t len){
    static const char hex[] = "0123456789abcdef";
    size_t n = 0;

    if(size == 0){
        return 0;
    }
    for(size_t i = 0; i < len; i++){
        const unsigned char c = (unsigned char)src[i];
        if(c >= 0x21 && c <= 0x7E && c != '\\'){
            if(n + 1 >= size){
                break;
            }
            dst[n++] = (char)c;
        }else{
            if(n + 4 >= size){
                break;
            }
            dst[n++] = '\\';
            dst[n++] = 'x';
            dst[n++] = hex[c >> 4];
            dst[n++] = hex[c & 0x0F];
        }
    }
    dst[n] = '\0';
    return n;
}

size_t log_buffer_timestamp(char *dst, size_t size){
    struct timespec ts;
    struct tm tm;

    clock_gettime(CLOCK_REALTIME, &ts);
    gmtime_r(&ts.tv_sec, &tm);
    const int n = snprintf(dst, size, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ",
                           tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                           tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000);
    if(n < 0){
        return 0;
    }
    return (size_t)n < size ? (size_t)n : size - 1;
}

void log_buffer_put(struct log_buffer_line *l, const char *fmt, ...){
    // Se reserva un byte para el '\n' final.
    const size_t cap = sizeof(l->buf) - 1;
    if(l->len >= cap){
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(l->buf + l->len, cap - l->len, fmt, ap);
    va_end(ap);
    if(n > 0){
        l->len += (size_t)n < cap - l->len ? (size_t)n : cap - l->len - 1;
    }
}

void log_buffer_put_escaped(struct log_buffer_line *l, const char *s){
    const size_t cap = sizeof(l->buf) - 1;
    if(l->len < cap){
        l->len += log_buffer_escape(l->buf + l->len, cap - l->len, s);
    }
}

void log_buffer_put_escaped_len(struct log_buffer_line *l, const char *s, size_t len){
    const size_t cap = sizeof(l->buf) - 1;
    if(l->len < cap){
        l->len += log_buffer_escape_len(l->buf + l->len, cap - l->len, s, len);
    }
}

void log_buffer_append_line(struct log_buffer *lb, struct log_buffer_line *l){
    if(l->len == 0 || l->buf[l->len - 1] != '\n'){
        l->buf[l->len++] = '\n';
    }
    log_buffer_append(lb, l->buf, l->len);
}
