# soluna-vg

Path table → triangle mesh for soluna's `shape` material.

An [extlua](https://blog.codingnow.com/2026/03/soluna_external_lib.html) module:
the engine keeps only a generic mesh material (`matshape`) plus a shared
`shape_bank`, while everything about turning vector paths into geometry lives
here.

```
path table (Lua) → flatten → stroke outline → libtess2 → AA fringe → geometry string
```

The output is a shape geometry header followed by a list of triangle vertices.
Both layouts are defined in Soluna's `extlua/shape_geo.h`. Build against a Soluna
checkout with `SHAPE_GEO_VERSION` 2. The geometry uses native byte order and is
packed into one Lua string:

```
| version | count | bbox(minx,miny,maxx,maxy) | format | vertices ...
|                    28-byte header                 |
```

With `antialias = false`, `format` is 0 and each vertex stores `x, y` (8 bytes).
With the default `antialias = true`, `format` is 1 and each vertex stores
`x, y, nx, ny, coverage` (20 bytes). On a single-sample target, the shader
moves the outer fringe along `(nx, ny)` by one physical pixel. Coverage
interpolates from 1 on the path to 0 at the outer edge.

## Layout

```
src/
  shape_tess.h        contour / geometry builder API
  shape_tess.c        flattening, stroke outline, libtess2, AA fringe
  lvg.c               ext.vg.geometry / fill / stroke
  vg_extlua.c         extlua entry (luaapi_init + extlua_init)
clibs/vg/make.lua     wasm side module (emcc)
Makefile              native .so / .dylib / .dll
docs/path_table.lua   path table format
test/vg.lua           engine side sample: rounded rect, star, ring, curve
3rd/libtess2          submodule
```

## Requirements

- a soluna checkout (`extlua/extlua.c`, `extlua/shape_geo.h`)
- `3rd/libtess2` — by Mikko Mononen, SGI-B-2.0

## Build

Native:

```bash
git submodule update --init
make SOLUNA_DIR=/path/to/soluna
# → build/lib/vg.so (or .dylib / .dll)
make test SOLUNA_DIR=/path/to/soluna
```

The module is linked together with `<soluna>/extlua/extlua.c`, so it does not
need the executable to export `lua_*` symbols.

WebAssembly side module: import `clibs/vg/make.lua` from the project root
`make.lua` when compiling with emcc. It assumes

```
<project>/
├── 3rd/soluna/          the engine
├── 3rd/soluna-vg/       this repository
└── make.lua
```

and resolves paths from the project root (`lm.basedir`), like pvz's
`clibs/pvzmat/make.lua`.

## Use

```lua
-- main.game: extlua_preload : vg / extlua_entry : extlua_init
local vg = require "ext.vg"

local parts = vg.geometry {
	{
		verbs = { { "M", 0, 0 }, { "L", 100, 0 }, { "L", 100, 60 }, { "L", 0, 60 }, { "Z" } },
		fill = 0xffff4040,
		stroke = 0xff202020,
		width = 2,
		join = "round",
	},
}
local ids = soluna.load_shapes(parts)		-- accepts parts or plain strings
batch:add(matshape.shape(ids[1], parts[1].color), 100, 100)
```

`vg.geometry(paths, opts)` returns
`{ geometry = string, color = integer, bbox = { minx, miny, maxx, maxy } }[]`.
`vg.fill(path, opts)` and `vg.stroke(path, opts)` return a single geometry
string, which is handy when the geometry is built in code (charts, rounded
rectangles, rings).

A path with both `fill` and `stroke` produces two parts, in that order.
A stroke of width zero produces no geometry.

Options (`opts`): `scale` (default 1), `tolerance` (curve and round stroke
approximation in input coordinates, default 0.25), `opacity` (extra alpha
multiplier), `winding` (`"nonzero"` / `"evenodd"`, overrides `path.rule`),
`antialias` (default `true`, set to `false` to output only solid triangles).

The path table format is documented in `docs/path_table.lua`.

## Limits

- fill: nonzero and even-odd winding (libtess2), holes and self-intersection
  included;
- stroke: miter / round / bevel joins, butt / round / square caps;
- AA fringes follow the tessellated boundary, including holes and edges split
  by self-intersections. Adjacent semi-transparent shapes each blend along
  their shared edge, and the fringe
  is on the outside of the path only, so a shape reads about half a pixel
  fatter than an exactly centered fringe would;
- unit is the logical pixel, like the rest of soluna. Use `opts.scale` to bake
  another size;
- the module is CPU side only: it produces strings, the engine uploads them
  once into `shape_bank`.

## License

[MIT](LICENSE)
