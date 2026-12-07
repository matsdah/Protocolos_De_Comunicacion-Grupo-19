#ifndef SOCKS5_H
#define SOCKS5_H

/**
 * socks5.h - constantes de RFC 1928 y RFC 1929. Dueño: Tony.
 */

#define SOCKS_VERSION      0x05
#define SOCKS_AUTH_VERSION 0x01

/** métodos de autenticación */
enum socks_method {
    SOCKS_METHOD_NO_AUTH       = 0x00,
    SOCKS_METHOD_USERPASS      = 0x02,
    SOCKS_METHOD_NO_ACCEPTABLE = 0xFF,
};

enum socks_cmd {
    SOCKS_CMD_CONNECT       = 0x01,
    SOCKS_CMD_BIND          = 0x02,
    SOCKS_CMD_UDP_ASSOCIATE = 0x03,
};

enum socks_atyp {
    SOCKS_ATYP_IPV4 = 0x01,
    SOCKS_ATYP_FQDN = 0x03,
    SOCKS_ATYP_IPV6 = 0x04,
};

/** campo REP de la respuesta */
enum socks_reply {
    SOCKS_REPLY_SUCCEEDED           = 0x00,
    SOCKS_REPLY_GENERAL_FAILURE     = 0x01,
    SOCKS_REPLY_NOT_ALLOWED         = 0x02,
    SOCKS_REPLY_NETWORK_UNREACHABLE = 0x03,
    SOCKS_REPLY_HOST_UNREACHABLE    = 0x04,
    SOCKS_REPLY_CONNECTION_REFUSED  = 0x05,
    SOCKS_REPLY_TTL_EXPIRED         = 0x06,
    SOCKS_REPLY_CMD_NOT_SUPPORTED   = 0x07,
    SOCKS_REPLY_ATYP_NOT_SUPPORTED  = 0x08,
};

#define SOCKS_REPLY_COUNT 9

/** largo máximo de usuario, contraseña y FQDN: viajan con un byte de longitud */
#define SOCKS_STR_MAX 255

/** mensaje más largo que se recibe (RFC 1929): VER ULEN UNAME PLEN PASSWD */
#define SOCKS_MSG_MAX (1 + 1 + SOCKS_STR_MAX + 1 + SOCKS_STR_MAX)

#endif
