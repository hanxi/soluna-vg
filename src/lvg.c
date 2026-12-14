#include <lua.h>
#include <lauxlib.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "shape_tess.h"

// ext.vg.geometry(paths, opts) -> { { geometry, color, bbox }, ... }
// ext.vg.fill(path, opts)     -> geometry string
// ext.vg.stroke(path, opts)   -> geometry string

struct opts {
	float scale;
	float tol;
	float opacity;
	const char *winding;
};

static uint32_t
apply_opacity(uint32_t c, float opacity) {
	if (!(c & 0xff000000))
		c |= 0xff000000;
	uint32_t a = (c >> 24) & 0xff;
	float f = (float)a * opacity + 0.5f;
	if (f > 255.0f)
		f = 255.0f;
	if (f < 0.0f)
		f = 0.0f;
	a = (uint32_t)f;
	return (a << 24) | (c & 0xffffff);
}

static int
has_field(lua_State *L, int index, const char *key) {
	int t = lua_getfield(L, index, key);
	lua_pop(L, 1);
	return t != LUA_TNIL;
}

static float
number_field(lua_State *L, int index, const char *key, float def) {
	if (lua_getfield(L, index, key) != LUA_TNUMBER) {
		lua_pop(L, 1);
		return def;
	}
	float v = (float)lua_tonumber(L, -1);
	lua_pop(L, 1);
	return v;
}

static const char *
string_field(lua_State *L, int index, const char *key, const char *def) {
	const char *s = def;
	if (lua_getfield(L, index, key) == LUA_TSTRING)
		s = lua_tostring(L, -1);
	lua_pop(L, 1);
	return s;
}

static uint32_t
color_field(lua_State *L, int index, const char *key, float opacity, int *has) {
	*has = 0;
	if (lua_getfield(L, index, key) != LUA_TNUMBER) {
		lua_pop(L, 1);
		return 0;
	}
	uint32_t c = (uint32_t)lua_tointeger(L, -1);
	lua_pop(L, 1);
	*has = 1;
	return apply_opacity(c, opacity);
}

// A path table may carry its own `opacity`, which multiplies the alpha of
// both its fill and its stroke. The `opts` multiplier applies on top.
static float
path_opacity(lua_State *L, int index, const struct opts *o) {
	float opacity = o->opacity * number_field(L, index, "opacity", 1.0f);
	if (opacity < 0.0f)
		opacity = 0.0f;
	return opacity;
}

static uint32_t
path_color(lua_State *L, int index, const char *key, const struct opts *o, int *has) {
	return color_field(L, index, key, path_opacity(L, index, o), has);
}

static void
read_opts(lua_State *L, int index, struct opts *o) {
	o->scale = 1.0f;
	o->tol = 0.25f;
	o->opacity = 1.0f;
	o->winding = NULL;
	if (lua_gettop(L) < index || lua_type(L, index) != LUA_TTABLE)
		return;
	o->scale = number_field(L, index, "scale", 1.0f);
	o->tol = number_field(L, index, "tolerance", 0.25f);
	o->opacity = number_field(L, index, "opacity", 1.0f);
	if (has_field(L, index, "winding"))
		o->winding = string_field(L, index, "winding", NULL);
}

static int
cap_value(const char *s) {
	if (s != NULL) {
		if (strcmp(s, "round") == 0)
			return VG_CAP_ROUND;
		if (strcmp(s, "square") == 0)
			return VG_CAP_SQUARE;
	}
	return VG_CAP_BUTT;
}

static int
join_value(const char *s) {
	if (s != NULL) {
		if (strcmp(s, "round") == 0)
			return VG_JOIN_ROUND;
		if (strcmp(s, "bevel") == 0)
			return VG_JOIN_BEVEL;
	}
	return VG_JOIN_MITER;
}

static float
verb_number(lua_State *L, int index, int k) {
	if (lua_geti(L, index, k) != LUA_TNUMBER) {
		lua_pop(L, 1);
		luaL_error(L, "verb argument %d must be a number", k);
		return 0.0f;
	}
	float v = (float)lua_tonumber(L, -1);
	lua_pop(L, 1);
	return v;
}

// Keep the verb strings alive while the loop body uses them: the table is a
// Lua value on the stack, so `lua_tostring` stays valid until the entry is
// popped.
static int
build_path(lua_State *L, int index, float scale, float tol, struct vg_path *p) {
	index = lua_absindex(L, index);
	if (lua_getfield(L, index, "verbs") != LUA_TTABLE) {
		lua_pop(L, 1);
		return luaL_error(L, "path.verbs must be a table");
	}
	int verbs = lua_gettop(L);
	int n = (int)luaL_len(L, verbs);
	int i;
	for (i = 1; i <= n; i++) {
		if (lua_geti(L, verbs, i) != LUA_TTABLE) {
			lua_pop(L, 2);
			return luaL_error(L, "verbs[%d] must be a table", i);
		}
		int verb = lua_gettop(L);
		if (lua_geti(L, verb, 1) != LUA_TSTRING) {
			lua_pop(L, 3);
			return luaL_error(L, "verbs[%d][1] must be a string", i);
		}
		const char *op = lua_tostring(L, -1);
		lua_pop(L, 1);
		switch (op[0]) {
		case 'M': {
			float x = verb_number(L, verb, 2) * scale;
			float y = verb_number(L, verb, 3) * scale;
			vg_path_move_to(p, x, y);
			break;
		}
		case 'L': {
			float x = verb_number(L, verb, 2) * scale;
			float y = verb_number(L, verb, 3) * scale;
			vg_path_line_to(p, x, y);
			break;
		}
		case 'C': {
			float x1 = verb_number(L, verb, 2) * scale;
			float y1 = verb_number(L, verb, 3) * scale;
			float x2 = verb_number(L, verb, 4) * scale;
			float y2 = verb_number(L, verb, 5) * scale;
			float x3 = verb_number(L, verb, 6) * scale;
			float y3 = verb_number(L, verb, 7) * scale;
			vg_path_cubic_to(p, x1, y1, x2, y2, x3, y3, tol * scale);
			break;
		}
		case 'Q': {
			float cx = verb_number(L, verb, 2) * scale;
			float cy = verb_number(L, verb, 3) * scale;
			float x = verb_number(L, verb, 4) * scale;
			float y = verb_number(L, verb, 5) * scale;
			vg_path_quad_to(p, cx, cy, x, y, tol * scale);
			break;
		}
		case 'Z':
		case 'z':
			vg_path_close(p);
			break;
		default:
			lua_pop(L, 2);
			return luaL_error(L, "Unknown verb %s", op);
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	return 0;
}

static void
push_part(lua_State *L, const struct vg_geometry *g, uint32_t color) {
	float minx, miny, maxx, maxy;
	vg_geometry_bbox(g, &minx, &miny, &maxx, &maxy);
	lua_createtable(L, 0, 3);
	lua_pushlstring(L, g->data, g->n);
	lua_setfield(L, -2, "geometry");
	lua_pushinteger(L, (lua_Integer)color);
	lua_setfield(L, -2, "color");
	lua_createtable(L, 4, 0);
	lua_pushnumber(L, minx);
	lua_rawseti(L, -2, 1);
	lua_pushnumber(L, miny);
	lua_rawseti(L, -2, 2);
	lua_pushnumber(L, maxx);
	lua_rawseti(L, -2, 3);
	lua_pushnumber(L, maxy);
	lua_rawseti(L, -2, 4);
	lua_setfield(L, -2, "bbox");
}

static int
push_fill(lua_State *L, int index, const struct opts *o, uint32_t color) {
	index = lua_absindex(L, index);
	struct vg_path path;
	struct vg_geometry geo;
	vg_path_init(&path);
	vg_geometry_init(&geo);
	int err = build_path(L, index, o->scale, o->tol, &path);
	if (err == 0) {
		const char *rule = string_field(L, index, "rule", "nonzero");
		int evenodd = strcmp(rule, "evenodd") == 0;
		if (o->winding != NULL)
			evenodd = strcmp(o->winding, "evenodd") == 0;
		if (vg_build_fill(&geo, &path, evenodd, o->tol) != 0 || vg_geometry_vertex_count(&geo) == 0)
			err = luaL_error(L, "Failed to tessellate the path");
	}
	if (err == 0) {
		push_part(L, &geo, color);
	}
	vg_geometry_free(&geo);
	vg_path_free(&path);
	return err == 0;
}

static int
push_stroke(lua_State *L, int index, const struct opts *o, uint32_t color) {
	index = lua_absindex(L, index);
	struct vg_path path;
	struct vg_geometry geo;
	vg_path_init(&path);
	vg_geometry_init(&geo);
	int err = build_path(L, index, o->scale, o->tol, &path);
	if (err == 0) {
		float width = number_field(L, index, "width", 1.0f) * o->scale;
		int cap = cap_value(string_field(L, index, "cap", "butt"));
		int join = join_value(string_field(L, index, "join", "miter"));
		float miter = number_field(L, index, "miter", 4.0f);
		const char *rule = string_field(L, index, "rule", "nonzero");
		int evenodd = strcmp(rule, "evenodd") == 0;
		if (vg_build_stroke(&geo, &path, width, cap, join, miter, evenodd, o->tol) != 0 ||
			vg_geometry_vertex_count(&geo) == 0)
			err = luaL_error(L, "Failed to stroke the path");
	}
	if (err == 0) {
		push_part(L, &geo, color);
	}
	vg_geometry_free(&geo);
	vg_path_free(&path);
	return err == 0;
}

static int
lgeometry(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	int n = (int)luaL_len(L, 1);
	lua_newtable(L);
	int out = 0;
	int i;
	for (i = 1; i <= n; i++) {
		if (lua_geti(L, 1, i) != LUA_TTABLE)
			return luaL_error(L, "paths[%d] must be a table", i);
		int has_fill, has_stroke;
		uint32_t fill = path_color(L, -1, "fill", &o, &has_fill);
		uint32_t stroke = path_color(L, -1, "stroke", &o, &has_stroke);
		if (!has_fill && !has_stroke) {
			has_fill = 1;
			fill = apply_opacity(0xff000000, path_opacity(L, -1, &o));
		}
		if (has_fill && push_fill(L, -1, &o, fill)) {
			lua_rawseti(L, -3, ++out);
		}
		// push_fill may have left an error; the stack is balanced otherwise
		if (has_stroke && push_stroke(L, -1, &o, stroke)) {
			lua_rawseti(L, -3, ++out);
		}
		lua_pop(L, 1);
	}
	return 1;
}

static int
lfill(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	struct vg_path path;
	struct vg_geometry geo;
	vg_path_init(&path);
	vg_geometry_init(&geo);
	if (build_path(L, 1, o.scale, o.tol, &path) != 0) {
		vg_path_free(&path);
		vg_geometry_free(&geo);
		return luaL_error(L, "Invalid path");
	}
	const char *rule = string_field(L, 1, "rule", "nonzero");
	int evenodd = strcmp(rule, "evenodd") == 0;
	if (o.winding != NULL)
		evenodd = strcmp(o.winding, "evenodd") == 0;
	int ok = vg_build_fill(&geo, &path, evenodd, o.tol) == 0 && vg_geometry_vertex_count(&geo) > 0;
	int vertex_n = vg_geometry_vertex_count(&geo);
	if (ok)
		lua_pushlstring(L, geo.data, geo.n);
	else
		lua_pushnil(L);
	lua_pushinteger(L, vertex_n);
	vg_geometry_free(&geo);
	vg_path_free(&path);
	return 2;
}

static int
lstroke(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	struct vg_path path;
	struct vg_geometry geo;
	vg_path_init(&path);
	vg_geometry_init(&geo);
	if (build_path(L, 1, o.scale, o.tol, &path) != 0) {
		vg_path_free(&path);
		vg_geometry_free(&geo);
		return luaL_error(L, "Invalid path");
	}
	float width = number_field(L, 1, "width", 1.0f) * o.scale;
	int cap = cap_value(string_field(L, 1, "cap", "butt"));
	int join = join_value(string_field(L, 1, "join", "miter"));
	float miter = number_field(L, 1, "miter", 4.0f);
	int ok = vg_build_stroke(&geo, &path, width, cap, join, miter, 0, o.tol) == 0 &&
		vg_geometry_vertex_count(&geo) > 0;
	int vertex_n = vg_geometry_vertex_count(&geo);
	if (ok)
		lua_pushlstring(L, geo.data, geo.n);
	else
		lua_pushnil(L);
	lua_pushinteger(L, vertex_n);
	vg_geometry_free(&geo);
	vg_path_free(&path);
	return 2;
}

int
luaopen_vg(lua_State *L) {
	luaL_checkversion(L);
	luaL_Reg l[] = {
		{ "geometry", lgeometry },
		{ "fill", lfill },
		{ "stroke", lstroke },
		{ NULL, NULL },
	};
	luaL_newlib(L, l);
	return 1;
}
