# soluna-vg

Path table → triangle mesh for soluna's `shape` material.

An [extlua](https://blog.codingnow.com/2026/03/soluna_external_lib.html) module:
Soluna stores and draws triangle meshes. This module converts vector paths
into triangles and computes each part’s bounding box.

```
path table (Lua) → flatten → stroke outline → libtess2 → AA fringe → geometry string
```

The output is a shape geometry header followed by a list of triangle vertices.
Both layouts are defined in Soluna's `extlua/shape_geo.h`. Build against a Soluna
checkout with `SHAPE_GEO_VERSION` 1. The geometry uses native byte order and is
packed into one Lua string:

```
| version | count | format | vertices ...
|      12-byte header      |
```

`vg.geometry` returns bounds separately in `part.bbox`. Build the engine
and module against the same `shape_geo.h`.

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
local geos = {}
for i, part in ipairs(parts) do
	geos[i] = part.geometry
end
local ids = soluna.load_shapes(geos)
for i, id in ipairs(ids) do
	batch:add(matshape.shape(id, parts[i].color), 100, 100)
end
```

`vg.geometry(paths, opts)` returns
`{ geometry = string, color = integer, bbox = { minx, miny, maxx, maxy } }[]`.
`vg.fill(path, opts)` and `vg.stroke(path, opts)` return a single geometry
string, which is handy when the geometry is built in code (charts, rounded
rectangles, rings).

`vg.geometry` emits the fill before the stroke. Colors use `0xAARRGGBB`.
A zero high byte means opaque `0xRRGGBB` shorthand. To hide a path, use
`opacity = 0`. Paints whose alpha rounds to zero after applying opacity
and strokes of width zero produce no geometry.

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
  once into the shape vertex buffer.

## License

[MIT](LICENSE)
