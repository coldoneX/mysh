# Makefile — сборка mysh.
#   make         обычная сборка (-O2)
#   make debug   отладочная: -g и -fsanitize=address,undefined
#   make clean   удалить результаты сборки
#   make test      автотесты (tests/test.c)
#   make valgrind  те же тесты под valgrind
#   make format  проверить оформление (clang-format --dry-run --Werror)
#   make tidy    статический анализ (clang-tidy)

CC       ?= gcc
CFLAGS   := -std=c2x -Wall -Wextra -D_POSIX_C_SOURCE=200809L
SRC_DIR  := src
BUILD    ?= release
OBJ_DIR  := build/$(BUILD)
TARGET   := mysh

ifeq ($(BUILD),debug)
    CFLAGS  += -g -O0 -fsanitize=address,undefined
    LDFLAGS += -fsanitize=address,undefined
else
    CFLAGS  += -O2
endif

SRCS := $(wildcard $(SRC_DIR)/*.c)
HDRS := $(wildcard $(SRC_DIR)/*.h)
OBJS := $(SRCS:$(SRC_DIR)/%.c=$(OBJ_DIR)/%.o)

.PHONY: all debug clean test valgrind format tidy

all: $(TARGET)

# отладочная сборка идёт в отдельный каталог, чтобы объектные файлы
# с санитайзерами и без них не смешивались
debug:
	$(MAKE) BUILD=debug $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(OBJ_DIR):
	mkdir -p $@

build/test: tests/test.c
	mkdir -p build
	$(CC) -std=c2x -Wall -Wextra -D_POSIX_C_SOURCE=200809L -o $@ $<

test: $(TARGET) build/test
	./build/test ./$(TARGET)

valgrind: $(TARGET) build/test
	./build/test --valgrind ./$(TARGET)

format:
	clang-format --dry-run --Werror $(SRCS) $(HDRS)

tidy:
	clang-tidy $(SRCS) -- $(CFLAGS)

clean:
	rm -rf build $(TARGET)

-include $(OBJS:.o=.d)