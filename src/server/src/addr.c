/**
 * addr.c - utilidades sobre direcciones. Dueño: Santi.
 */
#include "addr.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

socklen_t addr_normalize(const struct sockaddr *in, struct sockaddr_storage *out){
    memset(out, 0, sizeof(*out));

    if(in->sa_family == AF_INET){
        memcpy(out, in, sizeof(struct sockaddr_in));
        return sizeof(struct sockaddr_in);
    }
    if(in->sa_family != AF_INET6){
        return 0;
    }

    const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)in;
    if(!IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr)){
        memcpy(out, in, sizeof(*in6));
        return sizeof(*in6);
    }

    struct sockaddr_in *out4 = (struct sockaddr_in *)out;
    out4->sin_family = AF_INET;
    out4->sin_port   = in6->sin6_port;
    memcpy(&out4->sin_addr, &in6->sin6_addr.s6_addr[12], sizeof(out4->sin_addr));
    return sizeof(*out4);
}

uint16_t addr_port(const struct sockaddr *sa){
    switch(sa->sa_family){
        case AF_INET:
            return ntohs(((const struct sockaddr_in *)sa)->sin_port);
        case AF_INET6:
            return ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);
        default:
            return 0;
    }
}

const char *addr_to_str(const struct sockaddr *sa, char *buf, size_t size){
    struct sockaddr_storage ss;
    char ip[INET6_ADDRSTRLEN];

    if(sa == NULL || addr_normalize(sa, &ss) == 0){
        snprintf(buf, size, "-");
        return buf;
    }
    if(ss.ss_family == AF_INET){
        inet_ntop(AF_INET, &((struct sockaddr_in *)&ss)->sin_addr, ip, sizeof(ip));
        snprintf(buf, size, "%s:%u", ip, addr_port(sa));
    }else{
        inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&ss)->sin6_addr, ip, sizeof(ip));
        snprintf(buf, size, "[%s]:%u", ip, addr_port(sa));
    }
    return buf;
}

bool addr_same_ip(const struct sockaddr *a, const struct sockaddr *b){
    struct sockaddr_storage na, nb;

    if(addr_normalize(a, &na) == 0 || addr_normalize(b, &nb) == 0
       || na.ss_family != nb.ss_family){
        return false;
    }
    if(na.ss_family == AF_INET){
        return ((struct sockaddr_in *)&na)->sin_addr.s_addr
            == ((struct sockaddr_in *)&nb)->sin_addr.s_addr;
    }
    return IN6_ARE_ADDR_EQUAL(&((struct sockaddr_in6 *)&na)->sin6_addr,
                              &((struct sockaddr_in6 *)&nb)->sin6_addr);
}

bool addr_is_unspecified(const struct sockaddr *sa){
    struct sockaddr_storage n;

    if(sa == NULL || addr_normalize(sa, &n) == 0){
        return false;
    }
    if(n.ss_family == AF_INET){
        return ((struct sockaddr_in *)&n)->sin_addr.s_addr == htonl(INADDR_ANY);
    }
    return IN6_IS_ADDR_UNSPECIFIED(&((struct sockaddr_in6 *)&n)->sin6_addr);
}
