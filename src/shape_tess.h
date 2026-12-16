#ifndef soluna_vg_shape_tess_h
#define soluna_vg_shape_tess_h

#include <stddef.h>
#include <stdint.h>

// Path table (Lua) -> flattened contours -> triangles + AA fringe.

enum vg_cap {
	VG_CAP_BUTT = 0,
	VG_CAP_ROUND = 1,
	VG_CAP_SQUARE = 2,
};

enum vg_join {
	VG_JOIN_MITER = 0,
	VG_JOIN_ROUND = 1,
	VG_JOIN_BEVEL = 2,
};

struct vg_contour {
	float *pts;	// x, y pairs
	int n;		// point count
	int cap;	// point capacity
	int closed;
};

struct vg_path {
	struct vg_contour *c;
	int n;
	int cap;
	int oom;
};

struct vg_geometry {
	char *data;	// packed shape_geo_header + vertices
	size_t n;
	size_t cap;
	float minx, miny, maxx, maxy;
	int oom;
	int solid_only;	// omit the antialiasing fringe when the caller samples coverage
};

void vg_path_init(struct vg_path *p);
void vg_path_free(struct vg_path *p);
void vg_path_move_to(struct vg_path *p, float x, float y);
void vg_path_line_to(struct vg_path *p, float x, float y);
void vg_path_cubic_to(struct vg_path *p, float x1, float y1, float x2, float y2, float x3, float y3, float tol);
void vg_path_quad_to(struct vg_path *p, float x1, float y1, float x2, float y2, float tol);
void vg_path_close(struct vg_path *p);

void vg_geometry_init(struct vg_geometry *g);
void vg_geometry_free(struct vg_geometry *g);
void vg_geometry_reset(struct vg_geometry *g);

// Fill the contours with libtess2 (nonzero or even-odd winding), then add
// an anti-aliasing fringe along the tessellated boundary. Returns 0 on success.
int vg_build_fill(struct vg_geometry *g, struct vg_path *p, int evenodd, float tol);

// Fill the union of the stroke segments, joins, and open-contour caps.
// Returns 0 on success.
int vg_build_stroke(struct vg_geometry *g, struct vg_path *p, float width, int cap, int join, float miter, int evenodd, float tol);

// The bounding box of the geometry, valid after a successful build.
void vg_geometry_bbox(const struct vg_geometry *g, float *minx, float *miny, float *maxx, float *maxy);

// Vertex count of the geometry.
int vg_geometry_vertex_count(const struct vg_geometry *g);

#endif
