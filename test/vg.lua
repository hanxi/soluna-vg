-- bin/soluna modules/soluna-vg/test/vg.game
--
-- `vg.so` must be reachable through package.cpath, for example by copying the
-- native build next to the executable:
--
--   make SOLUNA_DIR=/path/to/soluna
--   cp build/lib/vg.so /path/to/soluna/

local soluna = require "soluna"
local matshape = require "soluna.material.shape"
local vg = require "ext.vg"

soluna.set_window_title "soluna-vg sample"

local function rounded_rect(x, y, w, h, r, color)
	return {
		verbs = {
			{ "M", x + r, y },
			{ "L", x + w - r, y },
			{ "Q", x + w, y, x + w, y + r },
			{ "L", x + w, y + h - r },
			{ "Q", x + w, y + h, x + w - r, y + h },
			{ "L", x + r, y + h },
			{ "Q", x, y + h, x, y + h - r },
			{ "L", x, y + r },
			{ "Q", x, y, x + r, y },
			{ "Z" },
		},
		fill = color,
	}
end

local function star(cx, cy, r1, r2, n, color)
	local verbs = {}
	for i = 0, n * 2 - 1 do
		local a = -math.pi / 2 + i * math.pi / n
		local r = (i % 2 == 0) and r1 or r2
		verbs[#verbs + 1] = {
			i == 0 and "M" or "L",
			cx + math.cos(a) * r,
			cy + math.sin(a) * r,
		}
	end
	verbs[#verbs + 1] = { "Z" }
	return { verbs = verbs, fill = color }
end

local function ring(cx, cy, r1, r2, color)
	local verbs = {}
	local i
	for i = 0, 32 do
		local a = i / 32 * math.pi * 2
		verbs[#verbs + 1] = {
			i == 0 and "M" or "L",
			cx + math.cos(a) * r1,
			cy + math.sin(a) * r1,
		}
	end
	verbs[#verbs + 1] = { "Z" }
	-- the inner contour runs the other way, so the nonzero rule punches a hole
	for i = 0, 32 do
		local a = -i / 32 * math.pi * 2
		verbs[#verbs + 1] = {
			i == 0 and "M" or "L",
			cx + math.cos(a) * r2,
			cy + math.sin(a) * r2,
		}
	end
	verbs[#verbs + 1] = { "Z" }
	return { verbs = verbs, fill = color }
end

local args = ...
local batch = args.batch

local parts = vg.geometry {
	rounded_rect(0, 0, 180, 64, 16, 0xffff6040),
	star(0, 0, 70, 28, 5, 0xffffd040),
	ring(0, 0, 60, 36, 0xff60c0ff),
	{
		verbs = {
			{ "M", -120, 0 },
			{ "C", -60, -80, 60, 80, 120, 0 },
		},
		stroke = 0xff40ff80,
		width = 4,
		cap = "round",
	},
}

local geos = {}
for i, part in ipairs(parts) do
	geos[i] = part.geometry
end
local ids = soluna.load_shapes(geos)

local callback = {}

function callback.frame(count)
	batch:add(matshape.shape(ids[1], parts[1].color), 80, 80)
	batch:add(matshape.shape(ids[2], parts[2].color), 400, 120)
	batch:add(matshape.shape(ids[3], parts[3].color), 600, 120)
	batch:add(matshape.shape(ids[4], parts[4].color), 200, 320)
	-- layer scaling must keep the 1 pixel AA width
	batch:layer(2, 0, 0, 0)
	batch:add(matshape.shape(ids[1], 0x80ffffff), 40, 300)
	batch:layer()
end

return callback
