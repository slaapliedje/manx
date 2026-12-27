/*
 * canvas.h - what a <canvas>'s 2D context draws on: pixels, and paths, pictures
 * and text's outlines drawn on them. Paths are filled and stroked by NanoSVG's
 * rasterizer (svg.c has it). Only where that is (MANX_SVG).
 */
#ifndef MANX_CANVAS_H
#define MANX_CANVAS_H

#include <stddef.h>

#define CANVAS_MAX	(4096L * 1024)		/* pixels */

struct canvas {
	int w, h;
	unsigned char *px;		/* R, G, B, A, not multiplied by A */
	unsigned char *clip;		/* a byte a pixel: how much of it may be drawn on, or NULL */
	void *ra;
	unsigned long version;		/* changes with what it shows */
};

/* how something new and what is there make one (globalCompositeOperation) */
enum { CV_OVER, CV_IN, CV_OUT, CV_ATOP, CV_DEST_OVER, CV_DEST_IN, CV_DEST_OUT, CV_DEST_ATOP,
	CV_LIGHTER, CV_COPY, CV_XOR, CV_MULTIPLY, CV_SCREEN, CV_DARKEN, CV_LIGHTEN };

struct cv_stop { float at; unsigned long rgba; };	/* R lowest */

struct cv_paint {
	int kind;			/* 0: colour; 1: linear, 2: radial gradient */
	unsigned long rgba;
	float xf[6];			/* a pixel to the gradient's own: linear, y goes from 0 to 1;
					 * radial, the distance from 0, 0 does */
	const struct cv_stop *stops;
	int nstops;
};

struct cv_look {
	float alpha;
	int op;
	int stroke, evenodd;
	float width, miter, dash_at;
	int cap, join;			/* 0 butt, 1 round, 2 square; 0 miter, 1 round, 2 bevel */
	const float *dash;
	int ndash;
};

int canvas_init(struct canvas *c, int w, int h);	/* 0, or -1 */
void canvas_free(struct canvas *c);

/* A path: numbers, 0 x y (go there), 1 x y (a line), 2 x1 y1 x2 y2 x y (a curve), 3
 * (closed), in pixels. */
void canvas_path(struct canvas *c, const float *p, size_t n, const struct cv_paint *paint,
	const struct cv_look *look);
/* A rectangle of one colour on whole pixels: 1, or 0: not one this can do */
int canvas_rect(struct canvas *c, float x, float y, float w, float h, unsigned long rgba,
	float alpha, int op);
/* Only inside this path from now on, too (p NULL: anywhere again) */
void canvas_clip(struct canvas *c, const float *p, size_t n, int evenodd);
/* A picture's part sx, sy, sw, sh, where m (its pixels to ours) puts it */
void canvas_picture(struct canvas *c, const unsigned char *px, int w, int h, const float *part,
	const float *m, float alpha, int op, int smooth);

/* Text in a TrueType font (its file, n bytes), size pixels: how wide; its outline
 * as a path (xmalloc'd, *np numbers), from 0, 0 on the base line. */
float canvas_text_width(const unsigned char *ttf, float size, const char *utf8);
float *canvas_text(const unsigned char *ttf, float size, const char *utf8, size_t *np);

/* as a PNG file (xmalloc'd, not packed) */
unsigned char *canvas_png(const struct canvas *c, size_t *n);

#endif /* MANX_CANVAS_H */
