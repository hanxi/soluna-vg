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
GEOMETRY_SRC = src/shape_tess.c src/lvg.c $(TESS_SRC)
SRC = $(GEOMETRY_SRC) src/vg_extlua.c $(SOLUNA_DIR)/extlua/extlua.c
LUA_DIR = $(SOLUNA_DIR)/3rd/lua
LUA_SRC = $(filter-out $(addprefix $(LUA_DIR)/,lua.c onelua.c ltests.c),$(wildcard $(LUA_DIR)/*.c))
GEOMETRY_HEADERS = src/shape_tess.h $(SOLUNA_DIR)/extlua/shape_geo.h

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(SRC) $(GEOMETRY_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC $(SHARED) $(INCLUDES) -o $@ $(SRC) -lm

test: build/geometry-test
	./build/geometry-test

build/geometry-test: test/geometry.c $(GEOMETRY_SRC) $(LUA_SRC) $(GEOMETRY_HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ test/geometry.c $(GEOMETRY_SRC) $(LUA_SRC) -lm

clean:
	rm -rf build
