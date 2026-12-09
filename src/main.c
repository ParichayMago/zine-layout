/* Zine layout desk: place one photo across a two-page spread, slide it
 * around, and read off what the fold and the trim edges do to it. */
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>

#include "layout.h"

#define MAX_SOURCE_SIDE 4096
#define GHOST_ALPHA 0.32
#define SNAP_PX 5.0

typedef struct {
    GtkWidget *window, *header, *canvas, *infobar, *info_label, *page_combo;
    GtkWidget *photo_buttons[3];
    GtkFileChooserNative *open_dialog;

    GArray *pages;
    PageSize page;

    GdkPixbuf *src; /* upright, at most MAX_SOURCE_SIDE on its long side */
    char *name;     /* the file's name, for display */
    int file_w;     /* the file's own pixel width, upright, before any reduction */
    double aspect;
    Placement place;
    gboolean filling; /* still at the automatic fill placement */

    /* The photo resampled to its on-screen size, so sliding is a plain copy. */
    cairo_surface_t *cache;
    int cache_w, cache_h;
    guint rebuild_id;

    gboolean dragging;
    double drag_x, drag_y; /* where the button went down */
    double drag_to_x, drag_to_y;
    Placement drag_start;
    Catch caught; /* what the photo is caught on while it is dragged */

    /* Rows of the readout strip, as offsets from its top; sized to the font. */
    struct {
        gboolean measured;
        double edges_y, rule_y, file_y, hint_y, height;
    } strip;
} App;

typedef struct {
    double scale;          /* screen px per page unit */
    double sx, sy, sw, sh; /* the spread on screen */
} View;

static const GdkRGBA DESK = {0.145, 0.149, 0.165, 1};
static const GdkRGBA PAPER = {0.985, 0.98, 0.965, 1};
static const GdkRGBA INK = {0.93, 0.93, 0.94, 1};
static const GdkRGBA CROPPED = {1.0, 0.70, 0.26, 1};
static const GdkRGBA BARE = {0.50, 0.76, 1.0, 1};
static const GdkRGBA STRIP = {0.105, 0.108, 0.12, 1};
static const GdkRGBA WARNING = {1.0, 0.36, 0.36, 1};
static const GdkRGBA CAUGHT = {0.38, 1.0, 0.72, 1};

#define HINT_MARKUP                                                                  \
    "<small>Drag to slide the photo  \xC2\xB7  Scroll to resize  \xC2\xB7  "            \
    "Shift-drag keeps it level  \xC2\xB7  Alt-drag ignores catches  \xC2\xB7  "         \
    "Arrow keys nudge</small>"

static int markup_height(App *a, const char *markup)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(a->canvas, NULL);
    pango_layout_set_markup(layout, markup, -1);
    int h;
    pango_layout_get_pixel_size(layout, NULL, &h);
    g_object_unref(layout);
    return h;
}

/* The strip never changes height: every row has its place whether or not it
 * has anything to say, so no reading moves when another appears. */
static void measure_strip(App *a)
{
    if (a->strip.measured)
        return;
    int edges = markup_height(a, "<span size=\"small\">Xg</span>\nXg\nXg\nXg");
    int line = markup_height(a, "Xg");
    int hint = markup_height(a, HINT_MARKUP);
    a->strip.edges_y = 10;
    a->strip.rule_y = a->strip.edges_y + edges + 8;
    a->strip.file_y = a->strip.rule_y + 1 + 7;
    a->strip.hint_y = a->strip.file_y + line + 7;
    a->strip.height = a->strip.hint_y + hint + 8;
    a->strip.measured = TRUE;
}

/* The canvas is the desk, where the spread lies with room around it for
 * whatever hangs off the paper, above an opaque strip of readouts. */
static View view_for(App *a, int W, int H)
{
    measure_strip(a);
    double uw = 2 * a->page.w, uh = a->page.h;
    double desk_h = H - a->strip.height;
    double side = MAX(W * 0.09, 56);
    double above = MAX(desk_h * 0.11, 56);
    double aw = MAX(W - 2 * side, 40);
    double ah = MAX(desk_h - 2 * above, 40);

    View v;
    v.scale = MIN(aw / uw, ah / uh);
    v.sw = 2 * round(uw * v.scale / 2); /* even, so the fold is on a pixel edge */
    v.scale = v.sw / uw;
    v.sh = round(uh * v.scale);
    v.sx = floor((W - v.sw) / 2);
    v.sy = floor(above + (ah - v.sh) / 2);
    return v;
}

static View canvas_view(App *a)
{
    return view_for(a, gtk_widget_get_allocated_width(a->canvas),
                    gtk_widget_get_allocated_height(a->canvas));
}

/* ---- photo cache ------------------------------------------------------ */

static void cache_target_size(const App *a, double screen_w, int *w, int *h)
{
    int sw = gdk_pixbuf_get_width(a->src), sh = gdk_pixbuf_get_height(a->src);
    double want = screen_w * gtk_widget_get_scale_factor(a->canvas);
    *w = (int)CLAMP(round(want), 1, sw);
    *h = MAX(1, (int)round((double)*w * sh / sw));
}

static void cache_drop(App *a)
{
    g_clear_pointer(&a->cache, cairo_surface_destroy);
    if (a->rebuild_id) {
        g_source_remove(a->rebuild_id);
        a->rebuild_id = 0;
    }
}

static void cache_build(App *a, int w, int h)
{
    g_clear_pointer(&a->cache, cairo_surface_destroy);
    GdkPixbuf *scaled;
    if (w == gdk_pixbuf_get_width(a->src))
        scaled = g_object_ref(a->src);
    else
        scaled = gdk_pixbuf_scale_simple(a->src, w, h, GDK_INTERP_BILINEAR);
    if (!scaled)
        return;
    a->cache = gdk_cairo_surface_create_from_pixbuf(scaled, 1, NULL);
    a->cache_w = gdk_pixbuf_get_width(scaled);
    a->cache_h = gdk_pixbuf_get_height(scaled);
    g_object_unref(scaled);
}

static gboolean cache_rebuild_cb(gpointer data)
{
    App *a = data;
    a->rebuild_id = 0;
    if (a->src) {
        View v = canvas_view(a);
        Rect r = placement_rect(a->place, a->aspect, &a->page);
        int w, h;
        cache_target_size(a, (r.x1 - r.x0) * v.scale, &w, &h);
        cache_build(a, w, h);
        gtk_widget_queue_draw(a->canvas);
    }
    return G_SOURCE_REMOVE;
}

/* ---- drawing ---------------------------------------------------------- */

static void set_rgba(cairo_t *cr, GdkRGBA c, double alpha)
{
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha * alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

static void bracket(cairo_t *cr, gboolean horizontal, double from, double to, double across,
                    GdkRGBA colour)
{
    set_rgba(cr, colour, 1);
    cairo_set_line_width(cr, 2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    if (horizontal) {
        cairo_move_to(cr, from, across);
        cairo_line_to(cr, to, across);
        cairo_move_to(cr, from, across - 5);
        cairo_line_to(cr, from, across + 5);
        cairo_move_to(cr, to, across - 5);
        cairo_line_to(cr, to, across + 5);
    } else {
        cairo_move_to(cr, across, from);
        cairo_line_to(cr, across, to);
        cairo_move_to(cr, across - 5, from);
        cairo_line_to(cr, across + 5, from);
        cairo_move_to(cr, across - 5, to);
        cairo_line_to(cr, across + 5, to);
    }
    cairo_stroke(cr);
}

/* Paints the photo into the current clip. */
static void paint_photo(App *a, cairo_t *cr, double px, double py, double pw, double ph,
                        double alpha)
{
    int sf = gtk_widget_get_scale_factor(a->canvas);
    double kx = pw / a->cache_w, ky = ph / a->cache_h;
    double ox = px, oy = py;
    if (fabs(pw * sf - a->cache_w) < 0.5) {
        /* One cache pixel per screen pixel: land on the pixel grid to stay sharp. */
        kx = ky = 1.0 / sf;
        ox = round(px * sf) / sf;
        oy = round(py * sf) / sf;
    }

    cairo_pattern_t *pattern = cairo_pattern_create_for_surface(a->cache);
    cairo_matrix_t m;
    cairo_matrix_init_scale(&m, 1 / kx, 1 / ky);
    cairo_matrix_translate(&m, -ox, -oy);
    cairo_pattern_set_matrix(pattern, &m);
    cairo_pattern_set_filter(pattern, CAIRO_FILTER_BILINEAR);
    cairo_set_source(cr, pattern);
    cairo_paint_with_alpha(cr, alpha);
    cairo_pattern_destroy(pattern);
}

static void draw_photo(App *a, cairo_t *cr, const View *v, int W, int H)
{
    Rect r = placement_rect(a->place, a->aspect, &a->page);
    double px = v->sx + r.x0 * v->scale, py = v->sy + r.y0 * v->scale;
    double pw = (r.x1 - r.x0) * v->scale, ph = (r.y1 - r.y0) * v->scale;

    int want_w, want_h;
    cache_target_size(a, pw, &want_w, &want_h);
    if (!a->cache)
        cache_build(a, want_w, want_h);
    if (!a->cache)
        return;
    if (a->cache_w != want_w) {
        /* Resizing: stretch the old copy now, resample once it settles. */
        if (a->rebuild_id)
            g_source_remove(a->rebuild_id);
        a->rebuild_id = g_timeout_add(90, cache_rebuild_cb, a);
    }

    /* Off the paper: the whole photo, faint, so what gets trimmed stays visible. */
    cairo_save(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_rectangle(cr, v->sx, v->sy, v->sw, v->sh);
    cairo_clip(cr);
    cairo_save(cr);
    cairo_rectangle(cr, px, py, pw, ph);
    cairo_clip(cr);
    paint_photo(a, cr, px, py, pw, ph, GHOST_ALPHA);
    cairo_restore(cr);
    cairo_restore(cr);

    /* Its full outline, except where that would just trace the paper's edge. */
    cairo_save(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_rectangle(cr, v->sx - 2, v->sy - 2, v->sw + 4, v->sh + 4);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.4);
    cairo_set_line_width(cr, 1);
    double dash[] = {4, 4};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_rectangle(cr, round(px) - 0.5, round(py) - 0.5, round(pw) + 1, round(ph) + 1);
    cairo_stroke(cr);
    cairo_restore(cr);

    /* On the paper: the part that prints. */
    cairo_save(cr);
    cairo_rectangle(cr, v->sx, v->sy, v->sw, v->sh);
    cairo_clip(cr);
    cairo_rectangle(cr, px, py, pw, ph);
    cairo_clip(cr);
    paint_photo(a, cr, px, py, pw, ph, 1);
    cairo_restore(cr);
}

/* While the photo is caught on the fold, the fold lights up along its whole
 * length and carries a mark at the point that took: a diamond at the
 * photo's centre, or an arrowhead at the middle of the caught edge,
 * pointing into the photo. Paper-edge catches leave the fold as it is. */
static void draw_fold_catch(App *a, cairo_t *cr, const View *v)
{
    if (a->caught != CATCH_FOLD_CENTRE && a->caught != CATCH_FOLD_LEFT_EDGE &&
        a->caught != CATCH_FOLD_RIGHT_EDGE)
        return;

    double fx = v->sx + v->sw / 2, top = v->sy, bottom = v->sy + v->sh;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_move_to(cr, fx, top - 20);
    cairo_line_to(cr, fx, bottom + 20);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
    cairo_set_line_width(cr, 4);
    cairo_stroke_preserve(cr);
    set_rgba(cr, CAUGHT, 1);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);

    Rect r = placement_rect(a->place, a->aspect, &a->page);
    double y0 = v->sy + r.y0 * v->scale, y1 = v->sy + r.y1 * v->scale;
    if (a->caught != CATCH_FOLD_CENTRE) {
        y0 = MAX(y0, top);
        y1 = MIN(y1, bottom);
    }
    double y = round(CLAMP((y0 + y1) / 2, top + 10, bottom - 10));

    if (a->caught == CATCH_FOLD_CENTRE) {
        cairo_move_to(cr, fx, y - 8);
        cairo_line_to(cr, fx + 8, y);
        cairo_line_to(cr, fx, y + 8);
        cairo_line_to(cr, fx - 8, y);
    } else {
        double into = a->caught == CATCH_FOLD_LEFT_EDGE ? 11 : -11;
        cairo_move_to(cr, fx, y - 8);
        cairo_line_to(cr, fx + into, y);
        cairo_line_to(cr, fx, y + 8);
    }
    cairo_close_path(cr);
    set_rgba(cr, CAUGHT, 1);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void draw_fold(App *a, cairo_t *cr, const View *v)
{
    double fx = v->sx + v->sw / 2;
    double reach = CLAMP(v->sw * 0.022, 6, 22);

    /* The pages dip into the gutter. */
    cairo_pattern_t *shade = cairo_pattern_create_linear(fx - reach, 0, fx + reach, 0);
    cairo_pattern_add_color_stop_rgba(shade, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(shade, 0.5, 0, 0, 0, 0.22);
    cairo_pattern_add_color_stop_rgba(shade, 1, 0, 0, 0, 0);
    cairo_rectangle(cr, fx - reach, v->sy, 2 * reach, v->sh);
    cairo_set_source(cr, shade);
    cairo_fill(cr);
    cairo_pattern_destroy(shade);

    cairo_set_line_width(cr, 1);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_move_to(cr, fx - 0.5, v->sy);
    cairo_line_to(cr, fx - 0.5, v->sy + v->sh);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.28);
    cairo_move_to(cr, fx + 0.5, v->sy);
    cairo_line_to(cr, fx + 0.5, v->sy + v->sh);
    cairo_stroke(cr);

    /* Fold marks beyond the paper. */
    set_rgba(cr, INK, 0.75);
    cairo_set_line_width(cr, 2);
    cairo_move_to(cr, fx, v->sy - 18);
    cairo_line_to(cr, fx, v->sy - 5);
    cairo_move_to(cr, fx, v->sy + v->sh + 5);
    cairo_line_to(cr, fx, v->sy + v->sh + 18);
    cairo_stroke(cr);

    if (a->src && a->dragging)
        draw_fold_catch(a, cr, v);

    /* Named above the paper, unless the photo's overhang is there to be seen. */
    PangoLayout *layout = gtk_widget_create_pango_layout(a->canvas, "fold");
    int w, h;
    pango_layout_get_pixel_size(layout, &w, &h);
    gboolean covered = FALSE;
    if (a->src) {
        Rect r = placement_rect(a->place, a->aspect, &a->page);
        double reach_x = (w / 2.0 + 6) / v->scale;
        covered = r.y0 < 0 && r.x0 < a->page.w + reach_x && r.x1 > a->page.w - reach_x;
    }
    if (!covered) {
        set_rgba(cr, INK, 0.8);
        cairo_move_to(cr, round(fx - w / 2.0), v->sy - 23 - h);
        pango_cairo_show_layout(cr, layout);
    }
    g_object_unref(layout);
}

/* Marks, on the desk, the extent of what each edge crops or leaves bare. */
static void draw_brackets(App *a, cairo_t *cr, const View *v)
{
    Rect r = placement_rect(a->place, a->aspect, &a->page);
    Crop c = placement_crop(a->place, a->aspect, &a->page);
    double right = v->sx + v->sw, bottom = v->sy + v->sh;
    double below = bottom + 14, beside = right + 14;

    struct {
        double amount, edge, photo;
        gboolean horizontal;
    } e[4] = {
        {c.left, v->sx, v->sx + r.x0 * v->scale, TRUE},
        {c.right, right, v->sx + r.x1 * v->scale, TRUE},
        {c.top, v->sy, v->sy + r.y0 * v->scale, FALSE},
        {c.bottom, bottom, v->sy + r.y1 * v->scale, FALSE},
    };

    /* Top and bottom crops are bracketed over the trimmed strip itself, just
     * inside its right end, where no left or right bracket can cross them. */
    double over_strip = MIN(right, e[1].photo) - 14;
    for (int i = 0; i < 4; i++) {
        if (length_is_flush(e[i].amount, &a->page))
            continue;
        double across = e[i].horizontal ? below : e[i].amount > 0 ? over_strip : beside;
        bracket(cr, e[i].horizontal, MIN(e[i].edge, e[i].photo), MAX(e[i].edge, e[i].photo), across,
                e[i].amount > 0 ? CROPPED : BARE);
    }
}

static char *hex_colour(GdkRGBA c)
{
    return g_strdup_printf("#%02X%02X%02X", (int)round(c.red * 255), (int)round(c.green * 255),
                           (int)round(c.blue * 255));
}

static void show_cell(App *a, cairo_t *cr, const char *markup, double x, double y, double width,
                      PangoEllipsizeMode ellipsize)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(a->canvas, NULL);
    pango_layout_set_markup(layout, markup, -1);
    pango_layout_set_width(layout, (int)MAX(width, 1) * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, ellipsize);
    cairo_move_to(cr, round(x), round(y));
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

/* Everything there is to read, off the desk so nothing covers the photo and
 * in fixed places so the numbers hold still while they change: one reading
 * per paper edge, then a line for the file and whether it can carry the
 * size it is placed at. */
static void draw_readouts(App *a, cairo_t *cr, int W, int H)
{
    measure_strip(a);
    double y0 = H - a->strip.height;
    set_rgba(cr, STRIP, 1);
    cairo_rectangle(cr, 0, y0, W, a->strip.height);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
    cairo_rectangle(cr, 0, y0, W, 1);
    cairo_rectangle(cr, 0, y0 + a->strip.rule_y, W, 1);
    cairo_fill(cr);
    if (!a->src)
        return;

    SpreadTrims trims = placement_trims(a->place, a->aspect, &a->page);
    const struct {
        const char *name, *base;
        EdgeTrim trim;
    } edges[4] = {
        {"Left edge", "width", trims.left},
        {"Top edge", "height", trims.top},
        {"Bottom edge", "height", trims.bottom},
        {"Right edge", "width", trims.right},
    };

    char *orange = hex_colour(CROPPED), *blue = hex_colour(BARE), *red = hex_colour(WARNING);
    double pad = 20, cell = (W - 2 * pad) / 4;
    set_rgba(cr, INK, 1);
    for (int i = 0; i < 4; i++) {
        EdgeTrim t = edges[i].trim;
        char len[32], share[16], bare[32];
        length_format(len, sizeof len, t.cropped, &a->page);
        share_format(share, sizeof share, t.share);
        length_format(bare, sizeof bare, t.bare, &a->page);

        GString *m = g_string_new(NULL);
        g_string_append_printf(m, "<span size=\"small\" alpha=\"62%%\">%s</span>\n", edges[i].name);
        if (t.cropped > 0)
            g_string_append_printf(m, "<span foreground=\"%s\"><b>%s</b></span> cropped\n", orange,
                                   len);
        else
            g_string_append_printf(m, "<b>%s</b> cropped\n", len);
        g_string_append_printf(m, "<span alpha=\"72%%\">%s of photo %s</span>", share,
                               edges[i].base);
        if (t.bare > 0)
            g_string_append_printf(m, "\n<span foreground=\"%s\">%s bare paper</span>", blue, bare);

        show_cell(a, cr, m->str, pad + i * cell, y0 + a->strip.edges_y, cell - 12,
                  PANGO_ELLIPSIZE_END);
        g_string_free(m, TRUE);
    }

    /* The file line keeps to the same columns: the name under the first two,
     * shortened in the middle to keep its extension, then width and ppi. */
    double file_y = y0 + a->strip.file_y;
    char *name = g_markup_escape_text(a->name, -1);
    show_cell(a, cr, name, pad, file_y, 2 * cell - 12, PANGO_ELLIPSIZE_MIDDLE);
    g_free(name);

    char *width = g_strdup_printf("<b>%d px</b> wide", a->file_w);
    show_cell(a, cr, width, pad + 2 * cell, file_y, cell - 12, PANGO_ELLIPSIZE_END);
    g_free(width);

    double ppi = placement_ppi(a->place, a->aspect, a->file_w, &a->page);
    char figure[32];
    ppi_format(figure, sizeof figure, ppi);
    char *res = ppi_is_low(ppi)
                    ? g_strdup_printf("<span foreground=\"%s\"><b>%s</b></span> at this size", red,
                                      figure)
                    : g_strdup_printf("<b>%s</b> at this size", figure);
    show_cell(a, cr, res, pad + 3 * cell, file_y, cell - 12, PANGO_ELLIPSIZE_END);
    g_free(res);
    g_free(orange);
    g_free(blue);
    g_free(red);

    set_rgba(cr, INK, 0.5);
    show_cell(a, cr, HINT_MARKUP, pad, y0 + a->strip.hint_y, W - 2 * pad, PANGO_ELLIPSIZE_END);
}

static void draw_empty(App *a, cairo_t *cr, const View *v)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(a->canvas, NULL);
    pango_layout_set_markup(layout,
                            "<span size=\"large\"><b>Open a photo</b></span>\n"
                            "or drop one onto the spread",
                            -1);
    pango_layout_set_width(layout, (int)(v->sw / 2 - 24) * PANGO_SCALE);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    int h;
    pango_layout_get_pixel_size(layout, NULL, &h);
    cairo_set_source_rgba(cr, 0.25, 0.25, 0.28, 1);
    cairo_move_to(cr, v->sx + v->sw / 2 + 12, v->sy + (v->sh - h) / 2);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, App *a)
{
    int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    View v = view_for(a, W, H);

    set_rgba(cr, DESK, 1);
    cairo_paint(cr);

    for (int i = 5; i >= 1; i--) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.07);
        rounded_rect(cr, v.sx - i, v.sy - i + 3, v.sw + 2 * i, v.sh + 2 * i, i + 1);
        cairo_fill(cr);
    }
    set_rgba(cr, PAPER, 1);
    cairo_rectangle(cr, v.sx, v.sy, v.sw, v.sh);
    cairo_fill(cr);

    if (a->src)
        draw_photo(a, cr, &v, W, H);
    else
        draw_empty(a, cr, &v);

    draw_fold(a, cr, &v);
    if (a->src)
        draw_brackets(a, cr, &v);
    draw_readouts(a, cr, W, H);
    return TRUE;
}

/* ---- placement changes ------------------------------------------------ */

static void set_placement(App *a, Placement p)
{
    a->place = placement_clamp(p, a->aspect, &a->page);
    a->filling = FALSE;
    gtk_widget_queue_draw(a->canvas);
}

static void fill_spread(App *a)
{
    if (!a->src)
        return;
    a->place = placement_fill(a->aspect, &a->page);
    a->filling = TRUE;
    gtk_widget_queue_draw(a->canvas);
}

/* Resize around a canvas point; negative coordinates mean the fold's centre. */
static void zoom_at(App *a, double factor, double x, double y)
{
    if (!a->src)
        return;
    View v = canvas_view(a);
    double ax = 0, ay = 0;
    if (x >= 0) {
        ax = (x - (v.sx + v.sw / 2)) / v.scale / a->page.h;
        ay = (y - (v.sy + v.sh / 2)) / v.scale / a->page.h;
    }
    set_placement(a, placement_zoom(a->place, factor, ax, ay));
}

static void nudge(App *a, double dx_px, double dy_px)
{
    if (!a->src)
        return;
    View v = canvas_view(a);
    Placement p = a->place;
    p.cx += dx_px / v.scale / a->page.h;
    p.cy += dy_px / v.scale / a->page.h;
    set_placement(a, p);
}

/* ---- loading ---------------------------------------------------------- */

static void show_error(App *a, const char *text)
{
    gtk_label_set_text(GTK_LABEL(a->info_label), text);
    gtk_widget_show(a->infobar);
    gtk_info_bar_set_revealed(GTK_INFO_BAR(a->infobar), TRUE);
}

static void hide_error(App *a)
{
    gtk_info_bar_set_revealed(GTK_INFO_BAR(a->infobar), FALSE);
    gtk_widget_hide(a->infobar);
}

static void set_grab_cursor(App *a, const char *name)
{
    GdkWindow *win = gtk_widget_get_window(a->canvas);
    if (!win)
        return;
    GdkCursor *cursor = name ? gdk_cursor_new_from_name(gdk_window_get_display(win), name) : NULL;
    gdk_window_set_cursor(win, cursor);
    g_clear_object(&cursor);
}

static void load_photo(App *a, const char *path)
{
    GError *err = NULL;
    GdkPixbuf *raw = gdk_pixbuf_new_from_file(path, &err);
    char *name = g_filename_display_basename(path);
    if (!raw) {
        char *msg;
        if (g_error_matches(err, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_UNKNOWN_TYPE))
            msg = g_strdup_printf("\xE2\x80\x9C%s\xE2\x80\x9D isn\xE2\x80\x99t a picture this app "
                                  "can open. Try a JPEG, PNG or TIFF.",
                                  name);
        else if (g_error_matches(err, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY))
            msg = g_strdup_printf("\xE2\x80\x9C%s\xE2\x80\x9D is too large to open.", name);
        else if (err->domain == GDK_PIXBUF_ERROR)
            msg = g_strdup_printf("\xE2\x80\x9C%s\xE2\x80\x9D looks damaged and couldn\xE2\x80\x99t "
                                  "be read.",
                                  name);
        else
            msg = g_strdup(err->message);
        show_error(a, msg);
        g_free(msg);
        g_free(name);
        g_error_free(err);
        return;
    }

    /* Phone photos are often stored sideways with a rotation tag. */
    GdkPixbuf *upright = gdk_pixbuf_apply_embedded_orientation(raw);
    g_object_unref(raw);
    int w = gdk_pixbuf_get_width(upright), h = gdk_pixbuf_get_height(upright);

    GdkPixbuf *src = upright;
    if (MAX(w, h) > MAX_SOURCE_SIDE) {
        double k = (double)MAX_SOURCE_SIDE / MAX(w, h);
        src = gdk_pixbuf_scale_simple(upright, MAX(1, (int)round(w * k)), MAX(1, (int)round(h * k)),
                                      GDK_INTERP_BILINEAR);
        g_object_unref(upright);
        if (!src) {
            char *msg = g_strdup_printf(
                "Couldn\xE2\x80\x99t open \xE2\x80\x9C%s\xE2\x80\x9D: not enough memory for a photo this large",
                name);
            show_error(a, msg);
            g_free(msg);
            g_free(name);
            return;
        }
    }

    cache_drop(a);
    g_clear_object(&a->src);
    a->src = src;
    a->aspect = (double)w / h;
    a->file_w = w;
    g_free(a->name);
    a->name = g_strdup(name);
    a->dragging = FALSE;
    hide_error(a);

    char *sub = g_strdup_printf("%d \xC3\x97 %d px", w, h);
    gtk_header_bar_set_title(GTK_HEADER_BAR(a->header), name);
    gtk_header_bar_set_subtitle(GTK_HEADER_BAR(a->header), sub);
    g_free(sub);
    g_free(name);

    for (guint i = 0; i < G_N_ELEMENTS(a->photo_buttons); i++)
        gtk_widget_set_sensitive(a->photo_buttons[i], TRUE);
    set_grab_cursor(a, "grab");
    fill_spread(a);
}

static void on_open_response(GtkNativeDialog *dlg, int response, App *a)
{
    if (response == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (path)
            load_photo(a, path);
        g_free(path);
    }
    g_clear_object(&a->open_dialog);
    gtk_widget_grab_focus(a->canvas);
}

static void on_open(GtkWidget *button, App *a)
{
    if (a->open_dialog)
        return;
    a->open_dialog = gtk_file_chooser_native_new(
        "Open a photo", GTK_WINDOW(a->window), GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(a->open_dialog);
    GtkFileFilter *images = gtk_file_filter_new();
    gtk_file_filter_set_name(images, "Images");
    gtk_file_filter_add_pixbuf_formats(images);
    gtk_file_chooser_add_filter(chooser, images);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(chooser, all);

    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(a->open_dialog), TRUE);
    g_signal_connect(a->open_dialog, "response", G_CALLBACK(on_open_response), a);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(a->open_dialog));
}

static void on_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, GtkSelectionData *sel,
                    guint info, guint time, App *a)
{
    char **uris = gtk_selection_data_get_uris(sel);
    gboolean ok = FALSE;
    if (uris && uris[0]) {
        char *path = g_filename_from_uri(uris[0], NULL, NULL);
        if (path) {
            load_photo(a, path);
            ok = TRUE;
        } else {
            show_error(a, "Only photos saved on this computer can be dropped here.");
        }
        g_free(path);
    }
    g_strfreev(uris);
    gtk_drag_finish(ctx, ok, FALSE, time);
}

/* ---- input ------------------------------------------------------------ */

static void end_drag(App *a)
{
    a->dragging = FALSE;
    a->caught = CATCH_NONE;
    set_grab_cursor(a, "grab");
    gtk_widget_queue_draw(a->canvas);
}

/* Moves the dragged photo to follow the pointer at (x, y). */
static void drag_to(App *a, double x, double y, guint state)
{
    a->drag_to_x = x;
    a->drag_to_y = y;
    double dx = x - a->drag_x, dy = y - a->drag_y;
    if (state & GDK_SHIFT_MASK) {
        if (fabs(dx) >= fabs(dy))
            dy = 0;
        else
            dx = 0;
    }
    View v = canvas_view(a);
    Placement p = a->drag_start;
    p.cx += dx / v.scale / a->page.h;
    p.cy += dy / v.scale / a->page.h;

    /* Within a few pixels of the fold or a paper edge the photo catches on
     * it, unless Alt is held to leave it a hair off. A direction the photo
     * hasn't been moved in is left where it was, though a catch it already
     * sits on exactly is still shown. */
    double reach = SNAP_PX / v.scale, held = 1e-6 * a->page.h;
    if (state & GDK_MOD1_MASK)
        reach = held = 0;
    p = placement_snap(p, a->aspect, &a->page, dx != 0 ? reach : held, dy != 0 ? reach : held,
                       &a->caught);
    set_placement(a, p);
}

static gboolean on_press(GtkWidget *w, GdkEventButton *e, App *a)
{
    gtk_widget_grab_focus(w);
    if (e->button != GDK_BUTTON_PRIMARY || e->type != GDK_BUTTON_PRESS || !a->src)
        return FALSE;
    a->dragging = TRUE;
    a->drag_x = a->drag_to_x = e->x;
    a->drag_y = a->drag_to_y = e->y;
    a->drag_start = a->place;
    a->caught = CATCH_NONE;
    set_grab_cursor(a, "grabbing");
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *e, App *a)
{
    if (!a->dragging)
        return FALSE;
    drag_to(a, e->x, e->y, e->state);
    return TRUE;
}

static gboolean on_release(GtkWidget *w, GdkEventButton *e, App *a)
{
    if (e->button != GDK_BUTTON_PRIMARY || !a->dragging)
        return FALSE;
    end_drag(a);
    return TRUE;
}

static gboolean on_grab_broken(GtkWidget *w, GdkEventGrabBroken *e, App *a)
{
    if (a->dragging)
        end_drag(a);
    return FALSE;
}

/* Pressing or letting go of Alt in the middle of a drag takes effect at
 * once, without waiting for the pointer to move. */
static gboolean on_alt(GtkWidget *w, GdkEventKey *e, App *a)
{
    if (!a->dragging || (e->keyval != GDK_KEY_Alt_L && e->keyval != GDK_KEY_Alt_R &&
                         e->keyval != GDK_KEY_Meta_L && e->keyval != GDK_KEY_Meta_R))
        return FALSE;
    guint state = e->type == GDK_KEY_PRESS ? e->state | GDK_MOD1_MASK : e->state & ~GDK_MOD1_MASK;
    drag_to(a, a->drag_to_x, a->drag_to_y, state);
    return TRUE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *e, App *a)
{
    double steps;
    if (e->direction == GDK_SCROLL_SMOOTH)
        steps = -e->delta_y;
    else if (e->direction == GDK_SCROLL_UP)
        steps = 1;
    else if (e->direction == GDK_SCROLL_DOWN)
        steps = -1;
    else
        return FALSE;
    if (steps != 0 && !a->dragging)
        zoom_at(a, pow(1.08, steps), e->x, e->y);
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, App *a)
{
    guint mods = e->state & gtk_accelerator_get_default_mod_mask();
    gboolean ctrl = mods == GDK_CONTROL_MASK;
    gboolean plain = mods == 0 || mods == GDK_SHIFT_MASK;
    double step = (mods & GDK_SHIFT_MASK) ? 10 : 1;

    if (ctrl && (e->keyval == GDK_KEY_o || e->keyval == GDK_KEY_O)) {
        on_open(NULL, a);
        return TRUE;
    }
    if (ctrl && (e->keyval == GDK_KEY_q || e->keyval == GDK_KEY_w)) {
        gtk_widget_destroy(a->window);
        return TRUE;
    }
    if (a->dragging || !(plain || ctrl))
        return FALSE;

    switch (e->keyval) {
    case GDK_KEY_0:
    case GDK_KEY_KP_0:
        fill_spread(a);
        return TRUE;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
        zoom_at(a, 1.08, -1, -1);
        return TRUE;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
        zoom_at(a, 1 / 1.08, -1, -1);
        return TRUE;
    }
    if (!plain)
        return FALSE;
    switch (e->keyval) {
    case GDK_KEY_Left:
        nudge(a, -step, 0);
        return TRUE;
    case GDK_KEY_Right:
        nudge(a, step, 0);
        return TRUE;
    case GDK_KEY_Up:
        nudge(a, 0, -step);
        return TRUE;
    case GDK_KEY_Down:
        nudge(a, 0, step);
        return TRUE;
    }
    return FALSE;
}

static void on_zoom_out(GtkWidget *b, App *a)
{
    zoom_at(a, 1 / 1.08, -1, -1);
}

static void on_zoom_in(GtkWidget *b, App *a)
{
    zoom_at(a, 1.08, -1, -1);
}

static void on_fill(GtkWidget *b, App *a)
{
    fill_spread(a);
}

static void on_page_changed(GtkComboBox *combo, App *a)
{
    int i = gtk_combo_box_get_active(combo);
    if (i < 0)
        return;
    a->page = g_array_index(a->pages, PageSize, i);
    if (a->src) {
        if (a->filling)
            fill_spread(a);
        else
            a->place = placement_clamp(a->place, a->aspect, &a->page);
    }
    gtk_widget_queue_draw(a->canvas);
    gtk_widget_grab_focus(a->canvas);
}

static void on_info_response(GtkInfoBar *bar, int response, App *a)
{
    hide_error(a);
}

static void on_style_updated(GtkWidget *w, App *a)
{
    a->strip.measured = FALSE;
    gtk_widget_queue_draw(w);
}

static void on_canvas_realize(GtkWidget *w, App *a)
{
    set_grab_cursor(a, a->src ? "grab" : NULL);
}

/* ---- window ----------------------------------------------------------- */

static GtkWidget *icon_button(const char *icon, const char *tooltip, GCallback cb, App *a)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tooltip);
    g_signal_connect(b, "clicked", cb, a);
    return b;
}

static void build_window(App *a, int active_page)
{
    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(a->window), 1100, 820);
    g_signal_connect(a->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(on_alt), a);
    g_signal_connect(a->window, "key-release-event", G_CALLBACK(on_alt), a);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(on_key), a);

    a->header = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(a->header), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(a->header), "Zine layout desk");
    gtk_window_set_titlebar(GTK_WINDOW(a->window), a->header);

    GtkWidget *open = gtk_button_new_with_label("Open\xE2\x80\xA6");
    gtk_widget_set_tooltip_text(open, "Open a photo (Ctrl+O)");
    g_signal_connect(open, "clicked", G_CALLBACK(on_open), a);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(a->header), open);

    a->page_combo = gtk_combo_box_text_new();
    for (guint i = 0; i < a->pages->len; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(a->page_combo),
                                       g_array_index(a->pages, PageSize, i).label);
    gtk_combo_box_set_active(GTK_COMBO_BOX(a->page_combo), active_page);
    gtk_widget_set_tooltip_text(a->page_combo, "Size of one page");
    gtk_widget_set_focus_on_click(a->page_combo, FALSE);
    g_signal_connect(a->page_combo, "changed", G_CALLBACK(on_page_changed), a);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(a->header), a->page_combo);

    GtkWidget *fill = gtk_button_new_with_label("Fill spread");
    gtk_widget_set_tooltip_text(fill, "Centre the photo and size it to cover both pages (0)");
    g_signal_connect(fill, "clicked", G_CALLBACK(on_fill), a);
    GtkWidget *zoom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(zoom), "linked");
    GtkWidget *out = icon_button("zoom-out-symbolic", "Make the photo smaller (\xE2\x88\x92)",
                                 G_CALLBACK(on_zoom_out), a);
    GtkWidget *in = icon_button("zoom-in-symbolic", "Make the photo larger (+)",
                                G_CALLBACK(on_zoom_in), a);
    gtk_box_pack_start(GTK_BOX(zoom), out, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(zoom), in, FALSE, FALSE, 0);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(a->header), fill);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(a->header), zoom);
    a->photo_buttons[0] = fill;
    a->photo_buttons[1] = out;
    a->photo_buttons[2] = in;
    for (guint i = 0; i < G_N_ELEMENTS(a->photo_buttons); i++) {
        gtk_widget_set_sensitive(a->photo_buttons[i], FALSE);
        gtk_widget_set_focus_on_click(a->photo_buttons[i], FALSE);
    }

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(a->window), box);

    a->infobar = gtk_info_bar_new();
    gtk_info_bar_set_message_type(GTK_INFO_BAR(a->infobar), GTK_MESSAGE_ERROR);
    gtk_info_bar_set_show_close_button(GTK_INFO_BAR(a->infobar), TRUE);
    a->info_label = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(a->info_label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(a->info_label), 0);
    gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(a->infobar))),
                      a->info_label);
    g_signal_connect(a->infobar, "response", G_CALLBACK(on_info_response), a);
    gtk_widget_set_no_show_all(a->infobar, TRUE);
    gtk_widget_show(a->info_label);
    gtk_box_pack_start(GTK_BOX(box), a->infobar, FALSE, FALSE, 0);

    a->canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(a->canvas, 620, 500);
    gtk_widget_set_can_focus(a->canvas, TRUE);
    gtk_widget_add_events(a->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                         GDK_BUTTON1_MOTION_MASK | GDK_SCROLL_MASK |
                                         GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(a->canvas, "draw", G_CALLBACK(on_draw), a);
    g_signal_connect(a->canvas, "realize", G_CALLBACK(on_canvas_realize), a);
    g_signal_connect(a->canvas, "style-updated", G_CALLBACK(on_style_updated), a);
    g_signal_connect(a->canvas, "button-press-event", G_CALLBACK(on_press), a);
    g_signal_connect(a->canvas, "motion-notify-event", G_CALLBACK(on_motion), a);
    g_signal_connect(a->canvas, "button-release-event", G_CALLBACK(on_release), a);
    g_signal_connect(a->canvas, "grab-broken-event", G_CALLBACK(on_grab_broken), a);
    g_signal_connect(a->canvas, "scroll-event", G_CALLBACK(on_scroll), a);
    gtk_drag_dest_set(a->canvas, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
    gtk_drag_dest_add_uri_targets(a->canvas);
    g_signal_connect(a->canvas, "drag-data-received", G_CALLBACK(on_drop), a);
    gtk_box_pack_start(GTK_BOX(box), a->canvas, TRUE, TRUE, 0);

    gtk_widget_show_all(a->window);
    gtk_widget_grab_focus(a->canvas);
}

static gboolean theme_installed(const char *name)
{
    if (!strcmp(name, "Adwaita") || !strcmp(name, "HighContrast"))
        return TRUE; /* built into GTK */

    GPtrArray *roots = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(roots, g_build_filename(g_get_user_data_dir(), "themes", NULL));
    g_ptr_array_add(roots, g_build_filename(g_get_home_dir(), ".themes", NULL));
    for (const char *const *d = g_get_system_data_dirs(); *d; d++)
        g_ptr_array_add(roots, g_build_filename(*d, "themes", NULL));

    gboolean found = FALSE;
    for (guint i = 0; i < roots->len && !found; i++) {
        for (int minor = gtk_get_minor_version() & ~1; minor >= 0 && !found; minor -= 2) {
            char *sub = g_strdup_printf("gtk-3.%d", minor);
            char *css = g_build_filename(roots->pdata[i], name, sub, "gtk.css", NULL);
            found = g_file_test(css, G_FILE_TEST_EXISTS);
            g_free(css);
            g_free(sub);
        }
    }
    g_ptr_array_free(roots, TRUE);
    return found;
}

/* A dark surround keeps the eye on the photo. GTK drops the dark variant
 * when the configured theme is missing, so name the built-in one then. */
static void use_dark_theme(void)
{
    GtkSettings *settings = gtk_settings_get_default();
    char *theme = NULL;
    g_object_get(settings, "gtk-theme-name", &theme, NULL);
    if (!g_getenv("GTK_THEME") && theme && !theme_installed(theme))
        g_object_set(settings, "gtk-theme-name", "Adwaita", NULL);
    g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
    g_free(theme);
}

int main(int argc, char **argv)
{
    char *page_spec = NULL;
    char **files = NULL;
    GOptionEntry entries[] = {
        {"page", 'p', 0, G_OPTION_ARG_STRING, &page_spec,
         "Size of one page: half-letter (default), a5, quarter-letter, a6, or e.g. 5x7in, 120x170mm",
         "SIZE"},
        {G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &files, NULL, "[PHOTO]"},
        {NULL}};
    GError *err = NULL;
    if (!gtk_init_with_args(&argc, &argv, "- lay a photo across a two-page zine spread", entries,
                            NULL, &err)) {
        g_printerr("zine-desk: %s\n", err->message);
        return 2;
    }

    App app = {0};
    App *a = &app;
    int n;
    const PageSize *presets = page_presets(&n);
    a->pages = g_array_new(FALSE, FALSE, sizeof(PageSize));
    g_array_append_vals(a->pages, presets, n);

    int active = 0;
    if (page_spec) {
        PageSize chosen;
        if (!page_size_parse(page_spec, &chosen)) {
            g_printerr("zine-desk: don't understand page size \"%s\". Try a5, half-letter, "
                       "5x7in or 120x170mm.\n",
                       page_spec);
            return 2;
        }
        active = -1;
        for (int i = 0; i < n; i++)
            if (!strcmp(presets[i].id, chosen.id))
                active = i;
        if (active < 0) {
            g_array_append_val(a->pages, chosen);
            active = n;
        }
    }
    a->page = g_array_index(a->pages, PageSize, active);

    use_dark_theme();
    build_window(a, active);
    if (files && files[0])
        load_photo(a, files[0]);

    gtk_main();

    cache_drop(a);
    g_clear_object(&a->src);
    g_free(a->name);
    g_array_free(a->pages, TRUE);
    g_strfreev(files);
    g_free(page_spec);
    return 0;
}
