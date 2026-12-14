#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "tesselator.h"
#include "shape_geo.h"
#include "shape_tess.h"

#define PI 3.14159265358979323846f
#define FLAT_TOL 0.25f
#define SAMPLE_EPS 0.25f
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
	if (grow_geometry(g, sizeof(struct shape_geo_vertex)))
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
	struct shape_geo_vertex *v = (struct shape_geo_vertex *)(g->data + g->n);
	v->x = x;
	v->y = y;
	v->nx = nx;
	v->ny = ny;
	v->coverage = coverage;
	g->n += sizeof(*v);
}

static void
finish_geometry(struct vg_geometry *g) {
	if (g->oom || g->data == NULL)
		return;
	struct shape_geo_header *h = (struct shape_geo_header *)g->data;
	h->version = SHAPE_GEO_VERSION;
	h->count = (uint32_t)((g->n - sizeof(*h)) / sizeof(struct shape_geo_vertex));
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
		if (c == NULL)
			return NULL;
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
	struct vg_contour *c = current_contour(p);
	if (c == NULL)
		return;
	if (c->n > 0)
		c = new_contour(p);
	if (c == NULL)
		return;
	contour_push(c, x, y);
}

void
vg_path_line_to(struct vg_path *p, float x, float y) {
	struct vg_contour *c = current_contour(p);
	if (c == NULL || c->n == 0) {
		vg_path_move_to(p, x, y);
		return;
	}
	float lx = c->pts[(c->n - 1) * 2];
	float ly = c->pts[(c->n - 1) * 2 + 1];
	if (fabsf(lx - x) < MERGE_EPS && fabsf(ly - y) < MERGE_EPS)
		return;
	contour_push(c, x, y);
}

void
vg_path_close(struct vg_path *p) {
	struct vg_contour *c = current_contour(p);
	if (c != NULL)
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
	struct vg_contour *c = current_contour(p);
	if (c == NULL || c->n == 0) {
		vg_path_move_to(p, x3, y3);
		return;
	}
	if (tol <= 0)
		tol = FLAT_TOL;
	float x0 = c->pts[(c->n - 1) * 2];
	float y0 = c->pts[(c->n - 1) * 2 + 1];
	flatten_cubic(p, x0, y0, x1, y1, x2, y2, x3, y3, tol, 0);
}

void
vg_path_quad_to(struct vg_path *p, float x1, float y1, float x2, float y2, float tol) {
	struct vg_contour *c = current_contour(p);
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
// winding

static int
winding_at(const struct vg_path *p, float x, float y) {
	int w = 0;
	int k;
	for (k = 0; k < p->n; k++) {
		const struct vg_contour *c = &p->c[k];
		if (c->n < 3)
			continue;
		int i;
		for (i = 0; i < c->n; i++) {
			int j = (i + 1) % c->n;
			float x0 = c->pts[i * 2], y0 = c->pts[i * 2 + 1];
			float x1 = c->pts[j * 2], y1 = c->pts[j * 2 + 1];
			if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
				float t = (y - y0) / (y1 - y0);
				if (x0 + t * (x1 - x0) > x)
					w += (y1 > y0) ? 1 : -1;
			}
		}
	}
	return w;
}

static int
inside_at(const struct vg_path *p, int evenodd, float x, float y) {
	int w = winding_at(p, x, y);
	return evenodd ? (w & 1) : (w != 0);
}

// ---------------------------------------------------------------------------
// tesselation

static int
tesselate(struct vg_geometry *g, const struct vg_path *p, int evenodd) {
	// libtess2 may keep the contour pointers until tessTesselate, so all
	// points live in one buffer that outlives the call.
	size_t total = 0;
	int k;
	for (k = 0; k < p->n; k++) {
		if (p->c[k].n >= 3)
			total += (size_t)p->c[k].n * 2;
	}
	if (total == 0)
		return -1;
	TESSreal *buf = (TESSreal *)malloc(total * sizeof(TESSreal));
	if (buf == NULL)
		return -1;
	TESStesselator *tess = tessNewTess(NULL);
	if (tess == NULL) {
		free(buf);
		return -1;
	}
	TESSreal *v = buf;
	int added = 0;
	for (k = 0; k < p->n; k++) {
		const struct vg_contour *c = &p->c[k];
		if (c->n < 3)
			continue;
		int i;
		for (i = 0; i < c->n * 2; i++)
			v[i] = (TESSreal)c->pts[i];
		tessAddContour(tess, 2, v, (int)sizeof(TESSreal) * 2, c->n);
		v += c->n * 2;
		++added;
	}
	int rule = evenodd ? TESS_WINDING_ODD : TESS_WINDING_NONZERO;
	if (added == 0 || !tessTesselate(tess, rule, TESS_POLYGONS, 3, 2, NULL)) {
		tessDeleteTess(tess);
		free(buf);
		return -1;
	}
	const TESSreal *verts = tessGetVertices(tess);
	const TESSindex *elems = tessGetElements(tess);
	int nelem = tessGetElementCount(tess);
	int i;
	for (i = 0; i < nelem; i++) {
		int j;
		for (j = 0; j < 3; j++) {
			TESSindex index = elems[i * 3 + j];
			if (index == TESS_UNDEF)
				continue;
			add_vertex(g, (float)verts[index * 2], (float)verts[index * 2 + 1], 0.0f, 0.0f, 1.0f);
		}
	}
	tessDeleteTess(tess);
	free(buf);
	return 0;
}

// ---------------------------------------------------------------------------
// anti-aliasing fringe

static void
add_fringe(struct vg_geometry *g, const struct vg_path *p, int evenodd, float eps) {
	int k;
	for (k = 0; k < p->n; k++) {
		const struct vg_contour *c = &p->c[k];
		if (c->n < 2)
			continue;
		int i;
		for (i = 0; i < c->n; i++) {
			int j = (i + 1) % c->n;
			float x0 = c->pts[i * 2], y0 = c->pts[i * 2 + 1];
			float x1 = c->pts[j * 2], y1 = c->pts[j * 2 + 1];
			float dx = x1 - x0, dy = y1 - y0;
			float len = sqrtf(dx * dx + dy * dy);
			if (len < MERGE_EPS)
				continue;
			float nx = -dy / len, ny = dx / len;
			float mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f;
			int w1 = inside_at(p, evenodd, mx + nx * eps, my + ny * eps);
			int w2 = inside_at(p, evenodd, mx - nx * eps, my - ny * eps);
			if (w1 == w2)
				continue;	// an interior edge of a self-intersection
			if (w1) {
				nx = -nx;
				ny = -ny;
			}
			add_vertex(g, x0, y0, nx, ny, 1.0f);
			add_vertex(g, x1, y1, nx, ny, 1.0f);
			add_vertex(g, x0, y0, nx, ny, 0.0f);
			add_vertex(g, x1, y1, nx, ny, 1.0f);
			add_vertex(g, x1, y1, nx, ny, 0.0f);
			add_vertex(g, x0, y0, nx, ny, 0.0f);
		}
	}
}

static int
build_geometry(struct vg_geometry *g, struct vg_path *p, int evenodd, float tol) {
	vg_geometry_reset(g);
	if (tesselate(g, p, evenodd))
		return -1;
	add_fringe(g, p, evenodd, tol > 0 ? tol : SAMPLE_EPS);
	finish_geometry(g);
	if (g->oom)
		return -1;
	return 0;
}

int
vg_build_fill(struct vg_geometry *g, struct vg_path *p, int evenodd, float tol) {
	return build_geometry(g, p, evenodd, tol);
}

// ---------------------------------------------------------------------------
// stroke outline

struct point_list {
	float *pts;
	int n, cap;
};

static void
plist_free(struct point_list *l) {
	free(l->pts);
	memset(l, 0, sizeof(*l));
}

static int
plist_push(struct point_list *l, float x, float y) {
	if (l->n == l->cap) {
		int cap = l->cap ? l->cap * 2 : 64;
		float *pts = (float *)realloc(l->pts, (size_t)cap * 2 * sizeof(float));
		if (pts == NULL)
			return -1;
		l->pts = pts;
		l->cap = cap;
	}
	l->pts[l->n * 2] = x;
	l->pts[l->n * 2 + 1] = y;
	++l->n;
	return 0;
}

static void
push_join(struct point_list *l, float px, float py, float n0x, float n0y,
	float n1x, float n1y, float hw, int join, float miter_limit, int side) {
	if (side < 0) {
		n0x = -n0x; n0y = -n0y;
		n1x = -n1x; n1y = -n1y;
	}
	switch (join) {
	case VG_JOIN_ROUND: {
		float a0 = atan2f(n0y, n0x);
		float a1 = atan2f(n1y, n1x);
		float da = a1 - a0;
		while (da > PI) da -= 2 * PI;
		while (da < -PI) da += 2 * PI;
		int segs = (int)(fabsf(da) / (PI / 8.0f)) + 1;
		if (segs > 32) segs = 32;
		int i;
		for (i = 0; i <= segs; i++) {
			float a = a0 + da * (float)i / (float)segs;
			if (plist_push(l, px + cosf(a) * hw, py + sinf(a) * hw))
				return;
		}
		break;
	}
	case VG_JOIN_BEVEL:
		plist_push(l, px + n0x * hw, py + n0y * hw);
		plist_push(l, px + n1x * hw, py + n1y * hw);
		break;
	default: {
		float mx = n0x + n1x, my = n0y + n1y;
		float len = sqrtf(mx * mx + my * my);
		float scale = 0.0f;
		if (len > 1e-6f) {
			mx /= len;
			my /= len;
			float d = mx * n0x + my * n0y;
			if (d > 1e-3f)
				scale = 1.0f / d;
		}
		if (scale <= 0.0f || scale > miter_limit) {
			plist_push(l, px + n0x * hw, py + n0y * hw);
			plist_push(l, px + n1x * hw, py + n1y * hw);
		} else {
			plist_push(l, px + mx * scale * hw, py + my * scale * hw);
		}
		break;
	}
	}
}

static void
push_cap(struct vg_contour *c, float px, float py, float dx, float dy,
	float hw, int kind, int end) {
	float nx = -dy, ny = dx;	// left normal
	if (kind == VG_CAP_BUTT)
		return;
	if (kind == VG_CAP_SQUARE) {
		if (end) {
			contour_push(c, px + dx * hw + nx * hw, py + dy * hw + ny * hw);
			contour_push(c, px + dx * hw - nx * hw, py + dy * hw - ny * hw);
		} else {
			contour_push(c, px - dx * hw - nx * hw, py - dy * hw - ny * hw);
			contour_push(c, px - dx * hw + nx * hw, py - dy * hw + ny * hw);
		}
		return;
	}
	// round
	int segs = 16;
	int i;
	for (i = 1; i < segs; i++) {
		float t = (float)i / (float)segs;
		float cs = cosf(t * PI);
		float sn = sinf(t * PI);
		float vx, vy;
		if (end) {
			vx = nx * cs + dx * sn;
			vy = ny * cs + dy * sn;
		} else {
			vx = -nx * cs - dx * sn;
			vy = -ny * cs - dy * sn;
		}
		float len = sqrtf(vx * vx + vy * vy);
		if (len < 1e-6f)
			continue;
		contour_push(c, px + vx / len * hw, py + vy / len * hw);
	}
}

// Append one side of a stroked contour. For closed contours this is a ring
// itself, for open ones a ribbon (two sides joined by caps).
static int
stroke_one(struct vg_path *out, const struct vg_contour *src, float hw, int cap, int join, float miter_limit) {
	int n = src->n;
	if (n < 2)
		return 0;
	struct point_list left = {0}, right = {0};
	int closed = src->closed;
	int i;
	for (i = 0; i < n; i++) {
		float px = src->pts[i * 2], py = src->pts[i * 2 + 1];
		float n0x, n0y, n1x, n1y;
		if (closed || (i > 0 && i < n - 1)) {
			int ip = (i == 0) ? n - 1 : i - 1;
			int in = (i == n - 1) ? 0 : i + 1;
			float ax = px - src->pts[ip * 2], ay = py - src->pts[ip * 2 + 1];
			float bx = src->pts[in * 2] - px, by = src->pts[in * 2 + 1] - py;
			float la = sqrtf(ax * ax + ay * ay);
			float lb = sqrtf(bx * bx + by * by);
			if (la < MERGE_EPS || lb < MERGE_EPS)
				continue;
			n0x = -ay / la; n0y = ax / la;
			n1x = -by / lb; n1y = bx / lb;
			push_join(&left, px, py, n0x, n0y, n1x, n1y, hw, join, miter_limit, 1);
			push_join(&right, px, py, n0x, n0y, n1x, n1y, hw, join, miter_limit, -1);
		} else if (i == 0) {
			float dx = src->pts[2] - px, dy = src->pts[3] - py;
			float l = sqrtf(dx * dx + dy * dy);
			if (l < MERGE_EPS)
				continue;
			n0x = -dy / l; n0y = dx / l;
			plist_push(&left, px + n0x * hw, py + n0y * hw);
			plist_push(&right, px - n0x * hw, py - n0y * hw);
		} else {
			float dx = px - src->pts[(i - 1) * 2];
			float dy = py - src->pts[(i - 1) * 2 + 1];
			float l = sqrtf(dx * dx + dy * dy);
			if (l < MERGE_EPS)
				continue;
			n0x = -dy / l; n0y = dx / l;
			plist_push(&left, px + n0x * hw, py + n0y * hw);
			plist_push(&right, px - n0x * hw, py - n0y * hw);
		}
	}
	if (left.n < 2 || right.n < 2) {
		plist_free(&left);
		plist_free(&right);
		return 0;
	}

	if (closed) {
		struct vg_contour *a = new_contour(out);
		struct vg_contour *b = new_contour(out);
		if (a == NULL || b == NULL)
			goto fail;
		a->closed = 1;
		b->closed = 1;
		for (i = 0; i < left.n; i++)
			contour_push(a, left.pts[i * 2], left.pts[i * 2 + 1]);
		// the inner ring runs the other way, so the nonzero fill leaves
		// the middle empty and only the band between them is drawn
		for (i = right.n - 1; i >= 0; i--)
			contour_push(b, right.pts[i * 2], right.pts[i * 2 + 1]);
	} else {
		struct vg_contour *c = new_contour(out);
		if (c == NULL)
			goto fail;
		c->closed = 1;
		for (i = 0; i < left.n; i++)
			contour_push(c, left.pts[i * 2], left.pts[i * 2 + 1]);
		float ex = src->pts[(n - 1) * 2], ey = src->pts[(n - 1) * 2 + 1];
		float dx = ex - src->pts[(n - 2) * 2], dy = ey - src->pts[(n - 2) * 2 + 1];
		float dl = sqrtf(dx * dx + dy * dy);
		if (dl < MERGE_EPS)
			goto fail;
		push_cap(c, ex, ey, dx / dl, dy / dl, hw, cap, 1);
		for (i = right.n - 1; i >= 0; i--)
			contour_push(c, right.pts[i * 2], right.pts[i * 2 + 1]);
		float sx = src->pts[0], sy = src->pts[1];
		dx = src->pts[2] - sx;
		dy = src->pts[3] - sy;
		dl = sqrtf(dx * dx + dy * dy);
		if (dl < MERGE_EPS)
			goto fail;
		push_cap(c, sx, sy, dx / dl, dy / dl, hw, cap, 0);
	}
	plist_free(&left);
	plist_free(&right);
	return 0;

fail:
	plist_free(&left);
	plist_free(&right);
	return -1;
}

int
vg_build_stroke(struct vg_geometry *g, struct vg_path *p, float width, int cap, int join, float miter, int evenodd, float tol) {
	(void)evenodd;
	struct vg_path outline;
	vg_path_init(&outline);
	float hw = width * 0.5f;
	if (hw <= 0.0f)
		hw = 0.5f;
	int i;
	for (i = 0; i < p->n; i++) {
		if (stroke_one(&outline, &p->c[i], hw, cap, join, miter > 0 ? miter : 4.0f)) {
			vg_path_free(&outline);
			return -1;
		}
	}
	// a stroke outline is a ring, always filled with the nonzero rule
	int r = build_geometry(g, &outline, 0, tol);
	vg_path_free(&outline);
	return r;
}
