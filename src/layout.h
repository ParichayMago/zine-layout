/* Spread geometry: where a photo sits on two facing pages and what the
 * trim edges take off it. No toolkit dependencies. */
#ifndef ZINE_LAYOUT_H
#define ZINE_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char id[32];
    char label[64];
    double w, h;      /* one page, in `unit` */
    const char *unit; /* "in" or "mm" */
} PageSize;

/* Photo position in page heights, measured from the centre of the spread
 * (the middle of the fold), so it survives a change of page size. */
typedef struct {
    double cx, cy; /* photo centre; +x right, +y down */
    double height; /* photo height */
} Placement;

/* Page units, origin at the spread's top-left corner. */
typedef struct {
    double x0, y0, x1, y1;
} Rect;

/* Per edge, in page units: positive is photo trimmed off beyond the edge,
 * negative is bare paper between the edge and the photo. */
typedef struct {
    double left, right, top, bottom;
} Crop;

#define PLACEMENT_MIN_HEIGHT 0.1
#define PLACEMENT_MAX_HEIGHT 12.0

const PageSize *page_presets(int *count);

/* Accepts a preset id ("a5") or a size such as "5.5x8.5in", "120x170mm",
 * "12x17cm". */
bool page_size_parse(const char *spec, PageSize *out);

/* Smallest centred placement that covers both pages. */
Placement placement_fill(double img_aspect, const PageSize *page);

Rect placement_rect(Placement p, double img_aspect, const PageSize *page);
Crop placement_crop(Placement p, double img_aspect, const PageSize *page);

/* Resize by `factor`, keeping the photo point under (ax, ay) where it is.
 * The anchor uses the same coordinates as Placement. */
Placement placement_zoom(Placement p, double factor, double ax, double ay);

/* Keep a sliver of the photo on the spread so it cannot be lost. */
Placement placement_clamp(Placement p, double img_aspect, const PageSize *page);

/* What a dragged photo has caught on, across the page. */
typedef enum {
    CATCH_NONE,
    CATCH_FOLD_CENTRE,     /* the photo's centre on the fold */
    CATCH_FOLD_LEFT_EDGE,  /* the photo's left edge on the fold */
    CATCH_FOLD_RIGHT_EDGE, /* the photo's right edge on the fold */
    CATCH_PAPER_LEFT,      /* the photo's left edge on the paper's left edge */
    CATCH_PAPER_RIGHT,     /* the photo's right edge on the paper's right edge */
} Catch;

/* Bring the photo onto the nearest line it lies within reach of. Across the
 * page those are the fold, for the photo's centre or either of its edges,
 * and the paper's two outside edges, each for the photo edge on its side;
 * down the page, the paper's top and bottom. Reaches are in page units, and
 * a reach of zero leaves that axis alone. Of two lines equally near, the one
 * listed first in Catch wins. `caught`, if given, reports what took hold
 * across the page. */
Placement placement_snap(Placement p, double img_aspect, const PageSize *page, double reach_x,
                         double reach_y, Catch *caught);

/* What one paper edge does to the photo. At most one of `cropped` and
 * `bare` is non-zero; anything too small to show at the page's display
 * precision counts as zero. */
typedef struct {
    double cropped; /* photo beyond the edge, page units */
    double bare;    /* paper showing between the edge and the photo, page units */
    double share;   /* `cropped` as a fraction of the photo's extent along the
                       trimmed axis: its width for left and right, its height
                       for top and bottom */
} EdgeTrim;

typedef struct {
    EdgeTrim left, right, top, bottom;
} SpreadTrims;

/* `photo_extent` is the photo's size, in page units, along the axis this
 * edge trims. */
EdgeTrim edge_trim(double crop_amount, double photo_extent, const PageSize *page);

SpreadTrims placement_trims(Placement p, double img_aspect, const PageSize *page);

/* "0%", "under 1%", "13%". */
void share_format(char *buf, size_t n, double share);

/* Resolution of a photo `pixel_width` pixels wide at the size it is placed,
 * in pixels per inch whatever unit the page is measured in. */
double placement_ppi(Placement p, double img_aspect, int pixel_width, const PageSize *page);

/* "26 ppi"; one decimal below 10. */
void ppi_format(char *buf, size_t n, double ppi);

/* Too coarse to print well. Judged on the figure as ppi_format shows it, so
 * a reading of "150 ppi" is never flagged. */
#define PPI_PRINTABLE 150
bool ppi_is_low(double ppi);

/* A length too small to show at the page's display precision. */
bool length_is_flush(double v, const PageSize *page);
void length_format(char *buf, size_t n, double v, const PageSize *page);

#endif
