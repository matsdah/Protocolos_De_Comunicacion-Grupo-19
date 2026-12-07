/**
 * nio.c - utilidades de E/S no bloqueante. Dueño: Santi.
 */
#include "nio.h"

#include <errno.h>

bool nio_would_block(void){
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
