#ifndef DIRECTION_H
#define DIRECTION_H

/**
 * direction.h - sentido de los datos en un túnel. Dueño: Santi.
 *
 * Los valores se usan como índice de arreglos: no cambiarlos.
 */
enum direction {
    /** del cliente al servidor de origen */
    DIR_C2O = 0,
    /** del servidor de origen al cliente */
    DIR_O2C = 1,
};

#define DIR_COUNT 2

#endif
