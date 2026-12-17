#include <lua.h>
#include <lauxlib.h>
#include <float.h>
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
	int winding;
	int solid_only;
};

struct geometry_job {
	struct vg_path path;
	struct vg_geometry geometry;
};

#define JOB_TYPE "ext.vg.geometry_job"

static void
clear_job(struct geometry_job *job) {
	vg_path_free(&job->path);
	vg_geometry_free(&job->geometry);
}

static int
close_job(lua_State *L) {
	clear_job(lua_touserdata(L, 1));
	return 0;
}

static struct geometry_job *
new_job(lua_State *L) {
	struct geometry_job *job = lua_newuserdatauv(L, sizeof(*job), 0);
	vg_path_init(&job->path);
	vg_geometry_init(&job->geometry);
	luaL_setmetatable(L, JOB_TYPE);
	lua_toclose(L, -1);
	return job;
}

static uint32_t
apply_opacity(uint32_t c, double opacity) {
	if (!(c & 0xff000000))
		c |= 0xff000000;
	uint32_t a = (c >> 24) & 0xff;
	double f = a * opacity + 0.5;
	if (f > 255.0f)
		f = 255.0f;
	if (f < 0.0f)
		f = 0.0f;
	a = (uint32_t)f;
	return (a << 24) | (c & 0xffffff);
}

static float
checked_float(lua_State *L, double value, const char *name) {
	if (!isfinite(value) || value < -FLT_MAX || value > FLT_MAX)
		luaL_error(L, "%s must be finite and fit in a float", name);
	return (float)value;
}

static float
number_field(lua_State *L, int index, const char *key, float def) {
	if (lua_getfield(L, index, key) != LUA_TNUMBER) {
		lua_pop(L, 1);
		return def;
	}
	float v = checked_float(L, lua_tonumber(L, -1), key);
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
color_field(lua_State *L, int index, const char *key, double opacity, int *has) {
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
static double
path_opacity(lua_State *L, int index, const struct opts *o) {
	double opacity = (double)o->opacity * number_field(L, index, "opacity", 1.0f);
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
	o->winding = -1;
	o->solid_only = 0;
	if (lua_gettop(L) < index || lua_type(L, index) != LUA_TTABLE)
		return;
	o->scale = number_field(L, index, "scale", 1.0f);
	o->tol = number_field(L, index, "tolerance", 0.25f);
	if (o->tol <= 0.0f)
		o->tol = 0.25f;
	o->tol = checked_float(L, (double)o->tol * fabsf(o->scale), "scaled tolerance");
	o->opacity = number_field(L, index, "opacity", 1.0f);
	const char *winding = string_field(L, index, "winding", NULL);
	if (winding != NULL)
		o->winding = strcmp(winding, "evenodd") == 0;
	if (lua_getfield(L, index, "antialias") == LUA_TBOOLEAN)
		o->solid_only = !lua_toboolean(L, -1);
	lua_pop(L, 1);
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
verb_number(lua_State *L, int index, int k, float scale) {
	if (lua_geti(L, index, k) != LUA_TNUMBER) {
		lua_pop(L, 1);
		luaL_error(L, "verb argument %d must be a number", k);
		return 0.0f;
	}
	float v = checked_float(L, lua_tonumber(L, -1) * scale, "scaled path coordinate");
	lua_pop(L, 1);
	return v;
}

static void
build_path(lua_State *L, int index, const struct opts *opts, struct vg_path *p) {
	float scale = opts->scale, tol = opts->tol;
	index = lua_absindex(L, index);
	if (lua_getfield(L, index, "verbs") != LUA_TTABLE) {
		lua_pop(L, 1);
		luaL_error(L, "path.verbs must be a table");
	}
	int verbs = lua_gettop(L);
	lua_Integer n = luaL_len(L, verbs);
	lua_Integer i;
	for (i = 1; i <= n; i++) {
		if (lua_geti(L, verbs, i) != LUA_TTABLE) {
			lua_pop(L, 2);
			luaL_error(L, "verbs[%I] must be a table", i);
		}
		int verb = lua_gettop(L);
		if (lua_geti(L, verb, 1) != LUA_TSTRING) {
			lua_pop(L, 3);
			luaL_error(L, "verbs[%I][1] must be a string", i);
		}
		const char op = *lua_tostring(L, -1);
		lua_pop(L, 1);
		switch (op) {
		case 'M': {
			float x = verb_number(L, verb, 2, scale);
			float y = verb_number(L, verb, 3, scale);
			vg_path_move_to(p, x, y);
			break;
		}
		case 'L': {
			float x = verb_number(L, verb, 2, scale);
			float y = verb_number(L, verb, 3, scale);
			vg_path_line_to(p, x, y);
			break;
		}
		case 'C': {
			float x1 = verb_number(L, verb, 2, scale);
			float y1 = verb_number(L, verb, 3, scale);
			float x2 = verb_number(L, verb, 4, scale);
			float y2 = verb_number(L, verb, 5, scale);
			float x3 = verb_number(L, verb, 6, scale);
			float y3 = verb_number(L, verb, 7, scale);
			vg_path_cubic_to(p, x1, y1, x2, y2, x3, y3, tol);
			break;
		}
		case 'Q': {
			float cx = verb_number(L, verb, 2, scale);
			float cy = verb_number(L, verb, 3, scale);
			float x = verb_number(L, verb, 4, scale);
			float y = verb_number(L, verb, 5, scale);
			vg_path_quad_to(p, cx, cy, x, y, tol);
			break;
		}
		case 'Z':
		case 'z':
			vg_path_close(p);
			break;
		default:
			lua_pop(L, 2);
			luaL_error(L, "Unknown verb at index %I", i);
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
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
render_fill(lua_State *L, int index, const struct opts *o, struct geometry_job *job) {
	build_path(L, index, o, &job->path);
	job->geometry.solid_only = o->solid_only;
	int evenodd = o->winding;
	if (evenodd < 0)
		evenodd = strcmp(string_field(L, index, "rule", "nonzero"), "evenodd") == 0;
	return vg_build_fill(&job->geometry, &job->path, evenodd, o->tol);
}

// Split flattened strokes into open runs. Each subpath restarts the pattern.
static int
dash_contour(struct vg_path *out, const struct vg_contour *src, const double *dash,
	int count, double offset, int *budget) {
	if (src->n < 2)
		return 0;
	int index = 0;
	while (offset >= dash[index]) {
		offset -= dash[index];
		index = (index + 1) % count;
	}
	double left = dash[index] - offset;
	int first = out->n;
	int starts_on = index % 2 == 0;
	int drawing = 0;
	int edges = src->closed ? src->n : src->n - 1;
	for (int i = 0; i < edges; i++) {
		const float *a = src->pts + 2 * i;
		const float *b = src->pts + 2 * ((i + 1) % src->n);
		double dx = (double)b[0] - a[0], dy = (double)b[1] - a[1];
		double len = hypot(dx, dy);
		if (!isfinite(len))
			return -1;
		for (double pos = 0; pos < len;) {
			if (left == 0) {
				if (--*budget < 0)
					return -1;
				index = (index + 1) % count;
				left = dash[index];
				continue;
			}
			double step = fmin(left, len - pos);
			double end = step == len - pos ? len : pos + step;
			if (end <= pos)
				return -1;
			if (index % 2 == 0) {
				if (!drawing)
					vg_path_move_to(out, a[0] + dx * (pos / len), a[1] + dy * (pos / len));
				vg_path_line_to(out, a[0] + dx * (end / len), a[1] + dy * (end / len));
				if (out->oom)
					return -1;
			}
			drawing = index % 2 == 0;
			left -= step;
			pos = end;
		}
	}
	// A run crossing the closing vertex needs a join there, not two caps.
	if (src->closed && starts_on && drawing) {
		if (out->n == first + 1) {
			vg_path_close(out);
		} else {
			struct vg_contour *head = &out->c[first];
			for (int i = 1; i < head->n; i++)
				vg_path_line_to(out, head->pts[2*i], head->pts[2*i+1]);
			head->n = 0;
		}
	}
	return out->oom ? -1 : 0;
}

static int
dash_path(lua_State *L, int index, float scale, struct vg_path *path) {
	if (lua_getfield(L, index, "dash") == LUA_TNIL) {
		lua_pop(L, 1);
		return 0;
	}
	luaL_checktype(L, -1, LUA_TTABLE);
	lua_Integer n = luaL_len(L, -1);
	if (n < 0 || n > 8)
		return luaL_error(L, "Expected up to 8 dash lengths");
	int count = (int)n;
	double dash[16], period = 0;
	for (int i = 0; i < count; i++) {
		lua_geti(L, -1, i + 1);
		double length = checked_float(L, luaL_checknumber(L, -1) * scale, "dash length");
		lua_pop(L, 1);
		if (length < 0)
			return luaL_error(L, "Negative dash length");
		dash[i] = length;
		period += length;
	}
	lua_pop(L, 1);
	if (period == 0)
		return 0;
	if (count % 2) {
		memcpy(dash + count, dash, count * sizeof(double));
		count *= 2;
		period *= 2;
	}
	double offset = fmod((double)number_field(L, index, "dash_offset", 0) * scale, period);
	if (offset < 0)
		offset += period;
	if (offset >= period)
		offset = 0;
	struct vg_path runs;
	vg_path_init(&runs);
	// Bound expansion for imported paths with extremely short dashes.
	int budget = 65536;
	for (int i = 0; i < path->n; i++) {
		if (dash_contour(&runs, &path->c[i], dash, count, offset, &budget)) {
			vg_path_free(&runs);
			return -1;
		}
	}
	vg_path_free(path);
	*path = runs;
	return 0;
}

static int
render_stroke(lua_State *L, int index, const struct opts *o, struct geometry_job *job) {
	build_path(L, index, o, &job->path);
	job->geometry.solid_only = o->solid_only;
	float width = number_field(L, index, "width", 1.0f);
	width = checked_float(L, (double)width * fabsf(o->scale), "scaled stroke width");
	int cap = cap_value(string_field(L, index, "cap", "butt"));
	int join = join_value(string_field(L, index, "join", "miter"));
	float miter = number_field(L, index, "miter", 4.0f);
	if (job->path.oom || dash_path(L, index, fabsf(o->scale), &job->path))
		return -1;
	return vg_build_stroke(&job->geometry, &job->path, width, cap, join, miter, 0, o->tol);
}

static int
lgeometry(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	lua_Integer n = luaL_len(L, 1);
	struct geometry_job *job = new_job(L);
	lua_newtable(L);
	lua_Integer out = 0;
	for (lua_Integer i = 1; i <= n; ++i) {
		if (lua_geti(L, 1, i) != LUA_TTABLE)
			return luaL_error(L, "paths[%I] must be a table", i);
		int index = lua_gettop(L);
		int has_fill, has_stroke;
		uint32_t fill = path_color(L, index, "fill", &o, &has_fill);
		uint32_t stroke = path_color(L, index, "stroke", &o, &has_stroke);
		if (!has_fill && !has_stroke) {
			fill = apply_opacity(0xff000000, path_opacity(L, index, &o));
		}
		// Never pass zero alpha to matshape, which accepts 24-bit RGB.
		if (fill >> 24) {
			if (render_fill(L, index, &o, job) || vg_geometry_vertex_count(&job->geometry) == 0)
				return luaL_error(L, "Failed to tessellate the path");
			push_part(L, &job->geometry, fill);
			lua_rawseti(L, -3, ++out);
			clear_job(job);
		}
		if (stroke >> 24) {
			if (render_stroke(L, index, &o, job))
				return luaL_error(L, "Failed to stroke the path");
			if (vg_geometry_vertex_count(&job->geometry) > 0) {
				push_part(L, &job->geometry, stroke);
				lua_rawseti(L, -3, ++out);
			}
			clear_job(job);
		}
		lua_pop(L, 1);
	}
	return 1;
}

static int
push_result(lua_State *L, const struct vg_geometry *geometry, int result) {
	int count = vg_geometry_vertex_count(geometry);
	if (result == 0 && count > 0)
		lua_pushlstring(L, geometry->data, geometry->n);
	else
		lua_pushnil(L);
	lua_pushinteger(L, count);
	return 2;
}

static int
lfill(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	struct geometry_job *job = new_job(L);
	int result = render_fill(L, 1, &o, job);
	return push_result(L, &job->geometry, result);
}

static int
lstroke(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	struct opts o;
	read_opts(L, 2, &o);
	struct geometry_job *job = new_job(L);
	int result = render_stroke(L, 1, &o, job);
	return push_result(L, &job->geometry, result);
}

int
luaopen_vg(lua_State *L) {
	luaL_checkversion(L);
	luaL_newmetatable(L, JOB_TYPE);
	lua_pushcfunction(L, close_job);
	lua_setfield(L, -2, "__close");
	lua_pop(L, 1);
	luaL_Reg l[] = {
		{ "geometry", lgeometry },
		{ "fill", lfill },
		{ "stroke", lstroke },
		{ NULL, NULL },
	};
	luaL_newlib(L, l);
	return 1;
}
