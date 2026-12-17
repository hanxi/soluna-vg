local vg = require "ext.vg"

local function decode(geometry)
	local version, count, format, offset = string.unpack("=I4I4I4", geometry)
	assert(version == 1 and count % 3 == 0)
	assert(format == 0 or format == 1)
	assert(#geometry == offset - 1 + count * (format == 0 and 8 or 20))
	local vertices = {}
	for i = 1, count do
		local x, y, nx, ny, coverage
		if format == 0 then
			x, y, offset = string.unpack("=ff", geometry, offset)
			nx, ny, coverage = 0, 0, 1
		else
			x, y, nx, ny, coverage, offset = string.unpack("=fffff", geometry, offset)
		end
		vertices[i] = {x = x, y = y, nx = nx, ny = ny, coverage = coverage}
	end
	return vertices, format
end

local function near(a, b)
	assert(math.abs(a - b) < 0.0001, ("%g != %g"):format(a, b))
end

local function solid_at(vertices, x, y)
	local function side(a, b)
		return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)
	end
	for i = 1, #vertices, 3 do
		local a, b, c = vertices[i], vertices[i + 1], vertices[i + 2]
		if a.coverage == 1 and b.coverage == 1 and c.coverage == 1 then
			local ab, bc, ca = side(a, b), side(b, c), side(c, a)
			if (ab >= 0 and bc >= 0 and ca >= 0) or (ab <= 0 and bc <= 0 and ca <= 0) then
				return true
			end
		end
	end
	return false
end

local function closed_circle()
	local k = 9 * 0.5522847498
	local path = {
		verbs = {
			{"M", 12, 3},
			{"C", 12+k, 3, 21, 12-k, 21, 12},
			{"C", 21, 12+k, 12+k, 21, 12, 21},
			{"C", 12-k, 21, 3, 12+k, 3, 12},
			{"C", 3, 12-k, 12-k, 3, 12, 3},
			{"Z"},
		},
		join = "round", width = 2,
	}
	path.stroke = 0xffffffff
	local bounds = vg.geometry({path})[1].bbox
	near(bounds[2] + bounds[4], 24)
	near(bounds[3] - bounds[1], bounds[4] - bounds[2])
end

local function mixed_contours()
	local path = {verbs = {
		{"M", 0, 0}, {"L", 3, 0},
		{"M", 0, 3}, {"L", 3, 3},
		{"M", 0, 6}, {"L", 3, 6},
		{"M", 10, 10}, {"L", 14, 10}, {"L", 14, 14}, {"L", 10, 14}, {"Z"},
	}, width = 2}
	path.stroke = 0xffffffff
	local bounds = vg.geometry({path})[1].bbox
	near(bounds[1], 0)
	near(bounds[2], -1)
	near(bounds[3], 15)
	near(bounds[4], 15)
end

local function fringe_boundaries()
	local line = {verbs = {{"M", 0, 0}, {"L", 10, 0}}, width = 0.1}
	local vertices = decode(vg.stroke(line))
	local sides = {}
	for _, v in ipairs(vertices) do
		if v.coverage == 0 then
			sides[("%d,%d"):format(math.floor(v.nx + 0.5), math.floor(v.ny + 0.5))] = true
		end
	end
	assert(sides["1,0"] and sides["-1,0"] and sides["0,1"] and sides["0,-1"],
		"thin stroke must have coverage on all four sides")
	local wedges = 0
	for i = 1, #vertices, 3 do
		local a, b, c = vertices[i], vertices[i + 1], vertices[i + 2]
		if a.x == b.x and b.x == c.x and a.y == b.y and b.y == c.y then
			wedges = wedges + 1
		end
	end
	assert(wedges == 4, "convex corners must connect their two coverage strips")
	local bow = {verbs = {
		{"M", 0, 0}, {"L", 8, 8}, {"L", 8, 0}, {"L", 0, 8}, {"Z"},
	}}
	vertices = decode(vg.fill(bow))
	for _, v in ipairs(vertices) do
		if v.coverage == 0 and v.x == 4 and v.y == 4 then
			return
		end
	end
	error("missing coverage at the split edges of the self-intersection")
end

local function winding_and_parts()
	local path = {verbs = {
		{"M", 0, 0}, {"L", 10, 0}, {"L", 10, 10}, {"L", 0, 10}, {"Z"},
		{"M", 2, 2}, {"L", 8, 2}, {"L", 8, 8}, {"L", 2, 8}, {"Z"},
	}, fill = 0xff0000ff, stroke = 0xffff0000, opacity = 0.5}
	local parts = vg.geometry({path}, {opacity = 0.5, winding = "evenodd"})
	assert(#parts == 2)
	assert(parts[1].color == 0x400000ff and parts[2].color == 0x40ff0000)
	local vertices = decode(parts[1].geometry)
	assert(solid_at(vertices, 1, 1) and not solid_at(vertices, 5, 5))
	assert(solid_at(decode(vg.fill(path, {winding = "nonzero"})), 5, 5))
	for _, v in ipairs(vertices) do
		if v.coverage == 0 and v.x == 2 and v.nx == 1 then
			return
		end
	end
	error("coverage on the inner edge must point into the hole")
end

local function solid_only_geometry()
	local path = {verbs = {
		{"M", 1, 1}, {"L", 7, 1}, {"L", 7, 7}, {"L", 1, 7}, {"Z"},
	}, fill = 0xff224466, stroke = 0xff553311, width = 0.25}
	local plain = vg.geometry({path}, {antialias = false})
	local bordered = vg.geometry({path})
	assert(#plain == 2 and #bordered == 2)
	for i, part in ipairs(plain) do
		local vertices, format = decode(part.geometry)
		local aa_vertices, aa_format = decode(bordered[i].geometry)
		assert(format == 0 and aa_format == 1)
		assert(#vertices < #aa_vertices)
		assert(part.color == bordered[i].color)
		assert(#part.bbox == 4 and #bordered[i].bbox == 4)
		for j, edge in ipairs(part.bbox) do
			near(edge, bordered[i].bbox[j])
		end
		for index, v in ipairs(vertices) do
			local aa = aa_vertices[index]
			assert(v.x == aa.x and v.y == aa.y and aa.coverage == 1)
		end
	end
	assert(vg.fill(path, {antialias = false}) == plain[1].geometry)
	assert(vg.stroke(path, {antialias = false}) == plain[2].geometry)
end

local function close_then_draw()
	local a = {verbs = {
		{"M", 0, 0}, {"L", 4, 0}, {"L", 4, 4}, {"Z"},
		{"L", 0, -5},
	}}
	local b = {verbs = {
		{"M", 0, 0}, {"L", 4, 0}, {"L", 4, 4}, {"Z"},
		{"M", 0, 0}, {"L", 0, -5},
	}}
	assert(vg.stroke(a) == vg.stroke(b))
end

local function round_tolerance()
	local path = {verbs = {{"M", 0, 0}, {"L", 12, 0}}, width = 1000, cap = "round"}
	local _, coarse = vg.stroke(path, {tolerance = 0.25})
	local _, fine = vg.stroke(path, {tolerance = 0.01})
	assert(fine > coarse, "round caps must honor the tolerance")
	path.verbs[3] = {"L", 12, 12}
	path.cap, path.join = "butt", "round"
	_, coarse = vg.stroke(path, {tolerance = 0.25})
	_, fine = vg.stroke(path, {tolerance = 0.01})
	assert(fine > coarse, "round joins must honor the tolerance")
end

local function overlapping_stroke()
	local square = {verbs = {
		{"M", 0, 0}, {"L", 10, 0}, {"L", 10, 10}, {"L", 0, 10}, {"Z"},
	}, width = 12}
	assert(solid_at(decode(vg.stroke(square)), 5, 5), "wide stroke must cover the center")
	square.width = 2
	assert(not solid_at(decode(vg.stroke(square)), 5, 5), "thin stroke must leave the center open")
	local doubled_back = {verbs = {{"M", 0, 0}, {"L", 10, 0}, {"L", 0, 0}}, join = "round", width = 2}
	local vertices = decode(vg.stroke(doubled_back))
	assert(solid_at(vertices, 5, 0), "overlapping segments must remain filled")
	assert(solid_at(vertices, 10.5, 0), "round turnaround must extend past the vertex")
end

local function invalid_numbers()
	local path = {verbs = {{"M", 0, 0}, {"L", 10, 0}, {"L", 0, 10}, {"Z"}}, fill = 0xffffffff}
	assert(not pcall(vg.geometry, {path}, {opacity = 0/0}))
	assert(not pcall(vg.stroke, path, {scale = math.huge}))
	path.verbs[3][2] = 1e100
	assert(not pcall(vg.fill, path))
end

local function malformed_path()
	local path = {verbs = {{"M", 0, 0}, {"L", 10, 0}, {"L", 0, 10}, {"Z"}, {"L", 4}}}
	for _ = 1, 100 do
		assert(not pcall(vg.geometry, {path}))
	end
	path.verbs[5] = nil
	assert(#vg.geometry({path}) == 1)
	path.width = math.huge
	assert(not pcall(vg.stroke, path))
end

local function zero_width()
	local path = {verbs = {{"M", 0, 0}, {"L", 10, 0}, {"L", 0, 10}, {"Z"}},
		stroke = 0xffffffff, width = 0}
	local geometry, count = vg.stroke(path)
	assert(geometry == nil and count == 0)
	assert(#vg.geometry({path}) == 0)
	path.fill = 0xffabcdef
	local parts = vg.geometry({path})
	assert(#parts == 1 and parts[1].color == path.fill)
end

local function opacity()
	local path = {verbs = {{"M", 0, 0}, {"L", 10, 0}, {"L", 0, 10}, {"Z"}},
		fill = 0x123456, stroke = 0xff654321, opacity = 0}
	assert(#vg.geometry({path}) == 0)
	path.opacity = 1
	assert(#vg.geometry({path}, {opacity = 0}) == 0)
	local parts = vg.geometry({path})
	assert(#parts == 2 and parts[1].color == 0xff123456)
	-- Alpha can round to zero independently for each paint.
	path.fill, path.opacity = 0x01123456, 0.25
	parts = vg.geometry({path})
	assert(#parts == 1 and parts[1].color == 0x40654321)
	path.fill, path.stroke = nil, nil
	assert(#vg.geometry({path}, {opacity = 0}) == 0)
end

local function dashed_stroke()
	local path = {
		verbs = {{"M", 0, 0}, {"L", 12, 0}, {"L", 12, 12}, {"L", 0, 12}, {"Z"}},
		width = 2, dash = {3, 2},
	}
	local vertices = decode(vg.stroke(path, {antialias = false}))
	assert(solid_at(vertices, 1, 0) and not solid_at(vertices, 4, 0))
	assert(solid_at(vertices, 12, 0.5) and not solid_at(vertices, 12, 2))
	assert(solid_at(vertices, 0, 2) and not solid_at(vertices, 0, 4))
	path.dash = {3}
	path.dash_offset = -1
	vertices = decode(vg.stroke(path, {scale = 2}))
	assert(not solid_at(vertices, 1, 0) and solid_at(vertices, 3, 0))
	assert(not solid_at(vertices, 10, 0))
end

local tests = {
	dashed_stroke = dashed_stroke,
	opacity = opacity,
	closed_circle = closed_circle,
	mixed_contours = mixed_contours,
	fringe_boundaries = fringe_boundaries,
	close_then_draw = close_then_draw,
	winding_and_parts = winding_and_parts,
	solid_only_geometry = solid_only_geometry,
	round_tolerance = round_tolerance,
	overlapping_stroke = overlapping_stroke,
	invalid_numbers = invalid_numbers,
	malformed_path = malformed_path,
	zero_width = zero_width,
}

local failed = {}
for name, test in pairs(tests) do
	local ok, err = pcall(test)
	if not ok then
		failed[#failed + 1] = name .. " " .. err
	end
end
assert(#failed == 0, "\n" .. table.concat(failed, "\n"))
print("soluna-vg geometry tests passed")
