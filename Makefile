CC       := gcc
CFLAGS   ?= -g -O0
CFLAGS   += -std=c11 -Wall -Wextra -pedantic -pthread -D_POSIX_C_SOURCE=200809L
LDFLAGS  += -pthread

SRC_DIR  := src
OBJ_DIR  := obj
BIN_DIR  := bin

TEST_SRCS := $(wildcard $(SRC_DIR)/*_test.c)
SRCS      := $(filter-out $(TEST_SRCS), $(wildcard $(SRC_DIR)/*.c))
OBJS      := $(SRCS:$(SRC_DIR)/%.c=$(OBJ_DIR)/%.o)
TESTS     := $(TEST_SRCS:$(SRC_DIR)/%.c=$(BIN_DIR)/%)
LIB       := $(OBJ_DIR)/libprotos.a

CHECK_CFLAGS := $(shell pkg-config --cflags check 2>/dev/null)
CHECK_LIBS   := $(shell pkg-config --libs check 2>/dev/null || echo -lcheck)

.PHONY: all test clean

# TODO: linkear bin/socks5d (servidor) y bin/client (monitoreo) cuando existan sus main.
all: $(LIB)

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# Los tests linkean contra la librería estática: algunos (buffer, selector)
# incluyen su .c directamente, y el archive evita símbolos duplicados.
$(BIN_DIR)/%_test: $(SRC_DIR)/%_test.c $(LIB) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CHECK_CFLAGS) $< -o $@ $(LDFLAGS) $(LIB) $(CHECK_LIBS)

test: $(TESTS)
	@set -e; for t in $(TESTS); do echo "== $$t"; ./$$t; done

$(OBJ_DIR) $(BIN_DIR):
	mkdir -p $@

clean:
	rm -rf $(OBJ_DIR) $(BIN_DIR)

-include $(OBJS:.o=.d)
