# soluna-vg native build (Linux / macOS / MinGW).
#
#   make SOLUNA_DIR=/path/to/soluna
#
# Produces build/lib/vg.so (or .dylib / .dll). The shared library contains
# libtess2 and <soluna>/extlua/extlua.c, so it can be dlopen'ed by a soluna
# executable built with hidden visibility.

SOLUNA_DIR ?= ../soluna
LIBTESS2_DIR ?= 3rd/libtess2

CC ?= cc
CFLAGS ?= -O2 -Wall
INCLUDES = -I$(SOLUNA_DIR)/extlua -I$(SOLUNA_DIR)/3rd/lua -I$(LIBTESS2_DIR)/Include

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  SHARED = -dynamiclib
  TARGET = build/lib/vg.dylib
else
  SHARED = -shared
  TARGET = build/lib/vg.so
endif

TESS_SRC := $(wildcard $(LIBTESS2_DIR)/Source/*.c)
SRC = src/shape_tess.c src/lvg.c src/vg_extlua.c $(SOLUNA_DIR)/extlua/extlua.c $(TESS_SRC)

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRC) src/shape_tess.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC $(SHARED) $(INCLUDES) -o $@ $(SRC) -lm

clean:
	rm -rf build
