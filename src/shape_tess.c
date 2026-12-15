#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "tesselator.h"
#include "shape_geo.h"
#include "shape_tess.h"

#define PI 3.14159265358979323846f
#define FLAT_TOL 0.25f
#define MERGE_EPS 1e-4f

// ---------------------------------------------------------------------------
// memory

static int
grow_geometry(struct vg_geometry *g, size_t need) {
	if (g->oom)
		return -1;
	if (g->n + need <= g->cap)
		return 0;
	size_t cap = g->cap ? g->cap : 4096;
	while (cap < g->n + need)
		cap *= 2;
	char *data = (char *)realloc(g->data, cap);
	if (data == NULL) {
		g->oom = 1;
		return -1;
	}
	g->data = data;
	g->cap = cap;
	return 0;
}

static void
add_vertex(struct vg_geometry *g, float x, float y, float nx, float ny, float coverage) {
	size_t stride = g->solid_only ? sizeof(struct shape_geo_position) : sizeof(struct shape_geo_vertex);
	if (grow_geometry(g, stride))
		return;
	struct shape_geo_header *h = (struct shape_geo_header *)g->data;
	if (g->n == sizeof(*h)) {
		h->minx = h->maxx = x;
		h->miny = h->maxy = y;
	} else {
		if (x < h->minx) h->minx = x;
		if (y < h->miny) h->miny = y;
		if (x > h->maxx) h->maxx = x;
		if (y > h->maxy) h->maxy = y;
	}
	if (g->solid_only) {
		struct shape_geo_position v = { x, y };
		memcpy(g->data + g->n, &v, sizeof(v));
	} else {
		struct shape_geo_vertex v = { x, y, nx, ny, coverage };
		memcpy(g->data + g->n, &v, sizeof(v));
	}
	g->n += stride;
}

static void
finish_geometry(struct vg_geometry *g) {
	if (g->oom || g->data == NULL)
		return;
	struct shape_geo_header *h = (struct shape_geo_header *)g->data;
	h->version = SHAPE_GEO_VERSION;
	h->format = g->solid_only ? SHAPE_GEO_POSITION : SHAPE_GEO_COVERAGE;
	size_t stride = g->solid_only ? sizeof(struct shape_geo_position) : sizeof(struct shape_geo_vertex);
	h->count = (uint32_t)((g->n - sizeof(*h)) / stride);
}

void
vg_geometry_init(struct vg_geometry *g) {
	memset(g, 0, sizeof(*g));
}

void
vg_geometry_free(struct vg_geometry *g) {
	free(g->data);
	memset(g, 0, sizeof(*g));
}

void
vg_geometry_reset(struct vg_geometry *g) {
	g->n = sizeof(struct shape_geo_header);
	g->oom = 0;
}

void
vg_geometry_bbox(const struct vg_geometry *g, float *minx, float *miny, float *maxx, float *maxy) {
	const struct shape_geo_header *h = (const struct shape_geo_header *)g->data;
	*minx = h->minx;
	*miny = h->miny;
	*maxx = h->maxx;
	*maxy = h->maxy;
}

int
vg_geometry_vertex_count(const struct vg_geometry *g) {
	if (g->data == NULL)
		return 0;
	const struct shape_geo_header *h = (const struct shape_geo_header *)g->data;
	return (int)h->count;
}

// ---------------------------------------------------------------------------
// contours

static int
contour_push(struct vg_contour *c, float x, float y) {
	if (c->n == c->cap) {
		int cap = c->cap ? c->cap * 2 : 64;
		float *pts = (float *)realloc(c->pts, (size_t)cap * 2 * sizeof(float));
		if (pts == NULL)
			return -1;
		c->pts = pts;
		c->cap = cap;
	}
	c->pts[c->n * 2] = x;
	c->pts[c->n * 2 + 1] = y;
	++c->n;
	return 0;
}

static struct vg_contour *
new_contour(struct vg_path *p) {
	if (p->n == p->cap) {
		int cap = p->cap ? p->cap * 2 : 4;
		struct vg_contour *c = (struct vg_contour *)realloc(p->c, (size_t)cap * sizeof(*c));
		if (c == NULL) {
			p->oom = 1;
			return NULL;
		}
		p->c = c;
		p->cap = cap;
	}
	struct vg_contour *c = &p->c[p->n++];
	memset(c, 0, sizeof(*c));
	return c;
}

static struct vg_contour *
current_contour(struct vg_path *p) {
	if (p->n == 0)
		return new_contour(p);
	return &p->c[p->n - 1];
}

static void
path_point(struct vg_path *p, struct vg_contour *c, float x, float y) {
	if (contour_push(c, x, y))
		p->oom = 1;
}

static struct vg_contour *
drawing_contour(struct vg_path *p) {
	if (p->oom)
		return NULL;
	struct vg_contour *c = current_contour(p);
	if (c != NULL && c->closed) {
		float x = c->pts[0], y = c->pts[1];
		c = new_contour(p);
		if (c != NULL)
			path_point(p, c, x, y);
	}
	return p->oom ? NULL : c;
}

void
vg_path_init(struct vg_path *p) {
	memset(p, 0, sizeof(*p));
}

void
vg_path_free(struct vg_path *p) {
	int i;
	for (i = 0; i < p->n; i++)
		free(p->c[i].pts);
	free(p->c);
	memset(p, 0, sizeof(*p));
}

void
vg_path_move_to(struct vg_path *p, float x, float y) {
	if (p->oom)
		return;
	struct vg_contour *c = current_contour(p);
	if (c == NULL)
		return;
	if (c->n > 0)
		c = new_contour(p);
	if (c == NULL)
		return;
	path_point(p, c, x, y);
}

void
vg_path_line_to(struct vg_path *p, float x, float y) {
	struct vg_contour *c = drawing_contour(p);
	if (c == NULL)
		return;
	if (c->n == 0) {
		path_point(p, c, x, y);
		return;
	}
	float lx = c->pts[(c->n - 1) * 2];
	float ly = c->pts[(c->n - 1) * 2 + 1];
	if (fabsf(lx - x) < MERGE_EPS && fabsf(ly - y) < MERGE_EPS)
		return;
	path_point(p, c, x, y);
}

void
vg_path_close(struct vg_path *p) {
	if (p->n == 0)
		return;
	struct vg_contour *c = &p->c[p->n - 1];
	if (c->n == 0 || c->closed)
		return;
	// The closing edge is implicit. A duplicate endpoint makes the stroke
	// skip both turns at the seam as degenerate.
	if (c->n > 1) {
		const float *last = &c->pts[(c->n - 1) * 2];
		float dx = last[0] - c->pts[0], dy = last[1] - c->pts[1];
		if (dx * dx + dy * dy < MERGE_EPS * MERGE_EPS)
			--c->n;
	}
	c->closed = 1;
}

// ---------------------------------------------------------------------------
// flattening

static float
point_line_dist(float x, float y, float x0, float y0, float x1, float y1) {
	float dx = x1 - x0;
	float dy = y1 - y0;
	float len2 = dx * dx + dy * dy;
	if (len2 < 1e-12f)
		return sqrtf((x - x0) * (x - x0) + (y - y0) * (y - y0));
	float t = ((x - x0) * dx + (y - y0) * dy) / len2;
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	float px = x0 + t * dx;
	float py = y0 + t * dy;
	return sqrtf((x - px) * (x - px) + (y - py) * (y - py));
}

static void
flatten_cubic(struct vg_path *p, float x0, float y0, float x1, float y1,
	float x2, float y2, float x3, float y3, float tol, int depth) {
	if (p->oom)
		return;
	if (depth >= 16 ||
		(point_line_dist(x1, y1, x0, y0, x3, y3) <= tol &&
		 point_line_dist(x2, y2, x0, y0, x3, y3) <= tol)) {
		vg_path_line_to(p, x3, y3);
		return;
	}
	float x01 = (x0 + x1) * 0.5f, y01 = (y0 + y1) * 0.5f;
	float x12 = (x1 + x2) * 0.5f, y12 = (y1 + y2) * 0.5f;
	float x23 = (x2 + x3) * 0.5f, y23 = (y2 + y3) * 0.5f;
	float x012 = (x01 + x12) * 0.5f, y012 = (y01 + y12) * 0.5f;
	float x123 = (x12 + x23) * 0.5f, y123 = (y12 + y23) * 0.5f;
	float xm = (x012 + x123) * 0.5f, ym = (y012 + y123) * 0.5f;
	flatten_cubic(p, x0, y0, x01, y01, x012, y012, xm, ym, tol, depth + 1);
	flatten_cubic(p, xm, ym, x123, y123, x23, y23, x3, y3, tol, depth + 1);
}

void
vg_path_cubic_to(struct vg_path *p, float x1, float y1, float x2, float y2, float x3, float y3, float tol) {
	struct vg_contour *c = drawing_contour(p);
	if (c == NULL || c->n == 0) {
		vg_path_move_to(p, x3, y3);
		return;
	}
	if (!(tol > 0) || !isfinite(tol))
		tol = FLAT_TOL;
	float x0 = c->pts[(c->n - 1) * 2];
	float y0 = c->pts[(c->n - 1) * 2 + 1];
	flatten_cubic(p, x0, y0, x1, y1, x2, y2, x3, y3, tol, 0);
}

void
vg_path_quad_to(struct vg_path *p, float x1, float y1, float x2, float y2, float tol) {
	struct vg_contour *c = drawing_contour(p);
	if (c == NULL || c->n == 0) {
		vg_path_move_to(p, x2, y2);
		return;
	}
	float x0 = c->pts[(c->n - 1) * 2];
	float y0 = c->pts[(c->n - 1) * 2 + 1];
	float c1x = x0 + (x1 - x0) * (2.0f / 3.0f);
	float c1y = y0 + (y1 - y0) * (2.0f / 3.0f);
	float c2x = x2 + (x1 - x2) * (2.0f / 3.0f);
	float c2y = y2 + (y1 - y2) * (2.0f / 3.0f);
	vg_path_cubic_to(p, c1x, c1y, c2x, c2y, x2, y2, tol);
}

// ---------------------------------------------------------------------------
// Tessellation and anti-aliasing along its output boundary.

static int
outward_normal(const TESSreal *vertices, const TESSindex *triangle, int edge,
	float *nx, float *ny) {
	const TESSreal *a = &vertices[triangle[edge] * 2];
	const TESSreal *b = &vertices[triangle[(edge + 1) % 3] * 2];
	const TESSreal *c = &vertices[triangle[(edge + 2) % 3] * 2];
	float dx = b[0] - a[0], dy = b[1] - a[1];
	float len = sqrtf(dx * dx + dy * dy);
	if (len == 0.0f)
		return 0;
	int winding = dx * (c[1] - a[1]) - dy * (c[0] - a[0]) < 0 ? -1 : 1;
	*nx = winding * dy / len;
	*ny = -winding * dx / len;
	return winding;
}

static void
add_fringe(struct vg_geometry *g, const TESSreal *vertices, const TESSindex *triangles,
	const TESSindex *triangle, int edge) {
	float nx, ny;
	int winding = outward_normal(vertices, triangle, edge, &nx, &ny);
	if (winding == 0)
		return;
	const TESSreal *a = &vertices[triangle[edge] * 2];
	int end = (edge + 1) % 3;
	TESSindex end_vertex = triangle[end];
	const TESSreal *b = &vertices[end_vertex * 2];
	add_vertex(g, a[0], a[1], nx, ny, 1.0f);
	add_vertex(g, b[0], b[1], nx, ny, 1.0f);
	add_vertex(g, a[0], a[1], nx, ny, 0.0f);
	add_vertex(g, b[0], b[1], nx, ny, 1.0f);
	add_vertex(g, b[0], b[1], nx, ny, 0.0f);
	add_vertex(g, a[0], a[1], nx, ny, 0.0f);

	// Follow the incident triangles to the next boundary edge at this corner.
	// The two strips leave a gap on a convex turn. A bevel triangle covers it.
	while (triangle[3 + end] != TESS_UNDEF) {
		triangle = &triangles[triangle[3 + end] * 6];
		for (end = 0; end < 3 && triangle[end] != end_vertex; ++end)
			;
		if (end == 3)
			return;
	}
	float mx, my;
	if (outward_normal(vertices, triangle, end, &mx, &my) &&
		(nx * my - ny * mx) * winding > 0.0f) {
		add_vertex(g, b[0], b[1], nx, ny, 1.0f);
		add_vertex(g, b[0], b[1], nx, ny, 0.0f);
		add_vertex(g, b[0], b[1], mx, my, 0.0f);
	}
}

static int
build_geometry(struct vg_geometry *g, const struct vg_path *p, int evenodd) {
	vg_geometry_reset(g);
	if (p->oom)
		return -1;
	TESStesselator *tess = tessNewTess(NULL);
	if (tess == NULL)
		return -1;
	int added = 0;
	for (int i = 0; i < p->n; ++i) {
		const struct vg_contour *c = &p->c[i];
		if (c->n < 3)
			continue;
		tessAddContour(tess, 2, c->pts, (int)sizeof(float) * 2, c->n);
		++added;
	}
	int rule = evenodd ? TESS_WINDING_ODD : TESS_WINDING_NONZERO;
	if (added == 0 || !tessTesselate(tess, rule, TESS_CONNECTED_POLYGONS, 3, 2, NULL)) {
		tessDeleteTess(tess);
		return -1;
	}
	const TESSreal *vertices = tessGetVertices(tess);
	const TESSindex *triangles = tessGetElements(tess);
	int count = tessGetElementCount(tess);
	for (int i = 0; i < count; ++i) {
		const TESSindex *triangle = &triangles[i * 6];
		for (int j = 0; j < 3; ++j) {
			const TESSreal *v = &vertices[triangle[j] * 2];
			add_vertex(g, v[0], v[1], 0.0f, 0.0f, 1.0f);
		}
	}
	if (!g->solid_only) {
		for (int i = 0; i < count; ++i) {
			const TESSindex *triangle = &triangles[i * 6];
			for (int j = 0; j < 3; ++j) {
				if (triangle[3 + j] == TESS_UNDEF)
					add_fringe(g, vertices, triangles, triangle, j);
			}
		}
	}
	tessDeleteTess(tess);
	finish_geometry(g);
	return g->oom ? -1 : 0;
}

int
vg_build_fill(struct vg_geometry *g, struct vg_path *p, int evenodd, float tol) {
	(void)tol;
	return build_geometry(g, p, evenodd);
}

// ---------------------------------------------------------------------------
// stroke outline

struct point {
	float x, y;
};

static struct point
offset(struct point p, struct point direction, float distance) {
	return (struct point){p.x + direction.x * distance, p.y + direction.y * distance};
}

static struct point
left_normal(struct point direction) {
	return (struct point){-direction.y, direction.x};
}

static int
outline_point(struct vg_contour *c, struct point p) {
	return contour_push(c, p.x, p.y);
}

static int
arc_segments(float angle, float radius, float tol, int minimum) {
	// The sagitta of a chord is 2 * radius * sin(step / 4)^2.
	float ratio = (tol / radius) * 0.5f;
	float step = ratio < 1.0f ? 4.0f * atan2f(sqrtf(ratio), sqrtf(1.0f - ratio)) : 2.0f * PI;
	float segments = ceilf(angle / step);
	if (segments > 65536.0f)
		return 65536;
	return segments > minimum ? (int)segments : minimum;
}

static int
round_corner(struct vg_contour *c, struct point center, struct point from,
	float angle, float radius, float tol, int minimum) {
	int segments = arc_segments(angle, radius, tol, minimum);
	float start = atan2f(from.y, from.x);
	for (int i = 1; i < segments; ++i) {
		float a = start - angle * (float)i / (float)segments;
		if (outline_point(c, offset(center, (struct point){cosf(a), sinf(a)}, radius)))
			return -1;
	}
	return 0;
}

// Each segment, join and cap contributes a clockwise filled contour. The
// nonzero winding rule forms their union, including when a stroke folds back
// or its width consumes the interior of a closed path.
static int
stroke_segment(struct vg_path *out, struct point start, struct point end,
	struct point direction, float hw) {
	struct vg_contour *c = new_contour(out);
	if (c == NULL)
		return -1;
	struct point normal = left_normal(direction);
	return outline_point(c, offset(start, normal, hw)) ||
		outline_point(c, offset(end, normal, hw)) ||
		outline_point(c, offset(end, normal, -hw)) ||
		outline_point(c, offset(start, normal, -hw));
}

static int
stroke_join(struct vg_path *out, struct point p, struct point prev, struct point next,
	float hw, int join, float miter_limit, float tol) {
	float turn = prev.x * next.y - prev.y * next.x;
	float dot = prev.x * next.x + prev.y * next.y;
	if (turn == 0.0f && dot >= 0.0f)
		return 0;
	// Only the outside of the turn needs a join. Order it clockwise.
	struct point from = left_normal(prev);
	struct point to = left_normal(next);
	if (turn > 0) {
		from = (struct point){next.y, -next.x};
		to = (struct point){prev.y, -prev.x};
	}
	struct vg_contour *c = new_contour(out);
	if (c == NULL || outline_point(c, p) || outline_point(c, offset(p, from, hw)))
		return -1;
	if (join == VG_JOIN_ROUND) {
		float angle = atan2f(fabsf(turn), dot);
		if (round_corner(c, p, from, angle, hw, tol, (int)(angle / (PI / 8.0f)) + 1))
			return -1;
	} else if (join == VG_JOIN_MITER) {
		float denom = 1.0f + dot;
		if (denom > 0.0f && sqrtf(2.0f / denom) <= miter_limit) {
			struct point miter = {(from.x + to.x) / denom, (from.y + to.y) / denom};
			if (outline_point(c, offset(p, miter, hw)))
				return -1;
		}
	}
	return outline_point(c, offset(p, to, hw));
}

static int
stroke_cap(struct vg_path *out, struct point p, struct point outward, float hw,
	int cap, float tol) {
	if (cap == VG_CAP_BUTT)
		return 0;
	struct vg_contour *c = new_contour(out);
	struct point normal = left_normal(outward);
	struct point a = offset(p, normal, hw), b = offset(p, normal, -hw);
	if (c == NULL || outline_point(c, a))
		return -1;
	if (cap == VG_CAP_SQUARE) {
		if (outline_point(c, offset(a, outward, hw)) || outline_point(c, offset(b, outward, hw)))
			return -1;
	} else if (round_corner(c, p, normal, PI, hw, tol, 16)) {
		return -1;
	}
	return outline_point(c, b);
}

static int
stroke_one(struct vg_path *out, const struct vg_contour *src, float hw, int cap, int join,
	float miter_limit, float tol) {
	if (src->n < 2)
		return 0;
	struct point first = {src->pts[0], src->pts[1]};
	struct point start = first, first_dir = {0}, prev = {0};
	int segments = 0;
	int edges = src->closed ? src->n : src->n - 1;
	for (int i = 0; i < edges; ++i) {
		int j = (i + 1) % src->n;
		struct point end = {src->pts[j * 2], src->pts[j * 2 + 1]};
		struct point dir = {end.x - start.x, end.y - start.y};
		float len = (float)sqrt((double)dir.x * dir.x + (double)dir.y * dir.y);
		if (!isfinite(len))
			return -1;
		if (len == 0.0f)
			continue;
		dir.x /= len;
		dir.y /= len;
		if (stroke_segment(out, start, end, dir, hw))
			return -1;
		if (segments == 0) {
			first_dir = dir;
		} else if (stroke_join(out, start, prev, dir, hw, join, miter_limit, tol)) {
			return -1;
		}
		prev = dir;
		start = end;
		++segments;
	}
	if (segments == 0)
		return 0;
	if (src->closed)
		return stroke_join(out, first, prev, first_dir, hw, join, miter_limit, tol);
	struct point backwards = {-first_dir.x, -first_dir.y};
	return stroke_cap(out, first, backwards, hw, cap, tol) ||
		stroke_cap(out, start, prev, hw, cap, tol);
}

int
vg_build_stroke(struct vg_geometry *g, struct vg_path *p, float width, int cap, int join, float miter, int evenodd, float tol) {
	(void)evenodd;
	if (p->oom || !isfinite(width) || width < 0.0f)
		return -1;
	float hw = width * 0.5f;
	if (hw == 0.0f) {
		vg_geometry_reset(g);
		finish_geometry(g);
		return 0;
	}
	struct vg_path outline;
	vg_path_init(&outline);
	if (!(tol > 0.0f) || !isfinite(tol))
		tol = FLAT_TOL;
	int i;
	for (i = 0; i < p->n; i++) {
		if (stroke_one(&outline, &p->c[i], hw, cap, join, miter > 0 ? miter : 4.0f, tol)) {
			vg_path_free(&outline);
			return -1;
		}
	}
	// Union the stroke pieces with the nonzero rule.
	int r = build_geometry(g, &outline, 0);
	vg_path_free(&outline);
	return r;
}
