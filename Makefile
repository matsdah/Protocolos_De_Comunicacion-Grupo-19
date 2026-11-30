# make              compila bin/socks5d y bin/client
# make test         compila y corre los tests unitarios (requiere la librería check)
# make SAN=1        compila con AddressSanitizer y UBSan (hacer `make clean` antes)
# make check-headers  verifica que cada header compile solo
# make stubs        lista los stubs que quedan por implementar
# make clean        borra los artefactos
#
# CFLAGS queda libre para el usuario: `make CFLAGS=-O2` no pisa los flags obligatorios.
#
# Los .c se descubren solos en cada carpeta: agregar un archivo no requiere tocar este Makefile.

CC     := gcc
CFLAGS ?= -g -O0

REQUIRED := -std=c11 -Wall -Wextra -pedantic -pthread -D_POSIX_C_SOURCE=200809L
comma    := ,
SAN_FLAGS := $(if $(SAN),-fsanitize=address$(comma)undefined -fno-omit-frame-pointer)
ALL_CFLAGS = $(REQUIRED) $(CFLAGS) $(SAN_FLAGS)
ALL_LDFLAGS = -pthread $(SAN_FLAGS) $(LDFLAGS)

OBJ_DIR := obj
BIN_DIR := bin

# Los -I fijan qué capa puede incluir a cuál: lib no ve a nadie, y el cliente no ve al servidor.
INC_lib    := -Isrc/lib
INC_shared := -Isrc/lib -Isrc/shared
INC_server := -Isrc/lib -Isrc/shared -Isrc/server
INC_client := -Isrc/lib -Isrc/shared -Isrc/client
INC_test   := $(INC_server)

objs = $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(wildcard src/$(1)/*.c))

LIB_OBJS    := $(call objs,lib) $(call objs,shared)
SERVER_OBJS := $(filter-out $(OBJ_DIR)/server/main.o,$(call objs,server))
CLIENT_OBJS := $(call objs,client)

LIB_A    := $(OBJ_DIR)/libprotos.a
SERVER_A := $(OBJ_DIR)/libserver.a

TESTS := $(patsubst test/unit/%.c,$(BIN_DIR)/%,$(wildcard test/unit/*_test.c))

CHECK_CFLAGS ?= $(shell pkg-config --cflags check 2>/dev/null)
CHECK_LIBS   ?= $(shell pkg-config --libs check 2>/dev/null || echo -lcheck)

.PHONY: all test check-headers stubs clean

all: $(BIN_DIR)/socks5d $(BIN_DIR)/client

$(BIN_DIR)/socks5d: $(OBJ_DIR)/server/main.o $(SERVER_A) $(LIB_A) | $(BIN_DIR)
	$(CC) -o $@ $^ $(ALL_LDFLAGS)

$(BIN_DIR)/client: $(CLIENT_OBJS) $(LIB_A) | $(BIN_DIR)
	$(CC) -o $@ $^ $(ALL_LDFLAGS)

# Se borra antes de crear: `ar r` no quita los objetos de archivos eliminados.
$(LIB_A): $(LIB_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

$(SERVER_A): $(SERVER_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

# $(*D) es la carpeta: elige el juego de -I de esa capa.
$(OBJ_DIR)/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) $(INC_$(*D)) -MMD -MP -c $< -o $@

# Los tests enlazan contra las librerías estáticas. Algunos (buffer, selector) incluyen su .c
# directamente para probar funciones estáticas; la librería evita símbolos duplicados.
$(BIN_DIR)/%_test: test/unit/%_test.c $(SERVER_A) $(LIB_A) | $(BIN_DIR)
	$(CC) $(ALL_CFLAGS) $(INC_test) $(CHECK_CFLAGS) $< -o $@ $(SERVER_A) $(LIB_A) $(ALL_LDFLAGS) $(CHECK_LIBS)

test: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== $$t"; ./$$t; done

check-headers:
	@set -e; \
	for h in src/lib/*.h;    do $(CC) $(REQUIRED) $(INC_lib)    -Wno-pedantic -fsyntax-only -x c $$h; done; \
	for h in src/shared/*.h; do $(CC) $(REQUIRED) $(INC_shared) -Wno-pedantic -fsyntax-only -x c $$h; done; \
	for h in src/server/*.h; do $(CC) $(REQUIRED) $(INC_server) -Wno-pedantic -fsyntax-only -x c $$h; done; \
	echo "headers OK"

stubs:
	@grep -rn "STUB(" src --include=*.c || echo "no quedan stubs"

$(BIN_DIR):
	mkdir -p $@

clean:
	rm -rf $(OBJ_DIR) $(BIN_DIR)

-include $(wildcard $(OBJ_DIR)/*/*.d)
