-- wasm side module for soluna-vg.
--
-- Imported from the project root make.lua when compiling with emcc:
--
--   lm:import "3rd/soluna-vg/clibs/vg/make.lua"
--
-- Native builds use this repository's Makefile instead.
--
-- Assumes the layout
--
--   <project>/3rd/soluna      the engine
--   <project>/3rd/soluna-vg   this repository
--
-- and resolves paths from the project root (`lm.basedir`), like pvz's
-- clibs/pvzmat/make.lua.

local lm = require "luamake"

local engine = lm.basedir / "3rd/soluna"
local root = lm.basedir / "3rd/soluna-vg"

lm:dll "vg" {
	sources = {
		root / "src/shape_tess.c",
		root / "src/lvg.c",
		root / "src/vg_extlua.c",
		tostring(root) .. "/3rd/libtess2/Source/*.c",
		engine / "extlua/extlua.c",
	},
	includes = {
		root / "3rd/libtess2/Include",
		engine / "3rd/lua",
		engine / "3rd",
		engine / "extlua",
	},
	emcc = {
		flags = { "-pthread", "-fPIC", "-fwasm-exceptions" },
		ldflags = { "-pthread", "-fwasm-exceptions" },
	},
}
