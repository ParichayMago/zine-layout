#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"

static int failures;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            failures++;                                                  \
        }                                                                \
    } while (0)

#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)

static PageSize page(const char *spec)
{
    PageSize p;
    memset(&p, 0, sizeof p);
    if (!page_size_parse(spec, &p)) {
        printf("FAIL: could not parse %s\n", spec);
        failures++;
    }
    return p;
}

static void test_page_sizes(void)
{
    PageSize p = page("half-letter");
    CHECK(NEAR(p.w, 5.5) && NEAR(p.h, 8.5) && !strcmp(p.unit, "in"));
    p = page("A5");
    CHECK(NEAR(p.w, 148) && NEAR(p.h, 210) && !strcmp(p.unit, "mm"));
    p = page("5x7in");
    CHECK(NEAR(p.w, 5) && NEAR(p.h, 7) && !strcmp(p.unit, "in") && !strcmp(p.id, "custom"));
    p = page(" 12 x 17.5 cm ");
    CHECK(NEAR(p.w, 120) && NEAR(p.h, 175) && !strcmp(p.unit, "mm"));

    PageSize q;
    CHECK(!page_size_parse("", &q));
    CHECK(!page_size_parse("letter-ish", &q));
    CHECK(!page_size_parse("5x7", &q));
    CHECK(!page_size_parse("5x7furlongs", &q));
    CHECK(!page_size_parse("0x7in", &q));
    CHECK(!page_size_parse("-5x7in", &q));
    CHECK(!page_size_parse("5x7in extra", &q));
    CHECK(!page_size_parse("nanxnanin", &q));
    CHECK(!page_size_parse("1x900in", &q));
}

/* A 4:3 photo on half letter: as tall as the page, a sliver over each side. */
static void test_fill_wide_photo(void)
{
    PageSize p = page("half-letter");
    double aspect = 4.0 / 3.0;
    Placement f = placement_fill(aspect, &p);
    CHECK(NEAR(f.height, 1) && NEAR(f.cx, 0) && NEAR(f.cy, 0));

    Crop c = placement_crop(f, aspect, &p);
    double over = (8.5 * aspect - 11) / 2;
    CHECK(NEAR(c.left, over) && NEAR(c.right, over));
    CHECK(NEAR(c.top, 0) && NEAR(c.bottom, 0));
}

/* A tall photo has to grow until it reaches both outside edges. */
static void test_fill_tall_photo(void)
{
    PageSize p = page("a5");
    double aspect = 3.0 / 4.0;
    Placement f = placement_fill(aspect, &p);
    Crop c = placement_crop(f, aspect, &p);
    CHECK(NEAR(c.left, 0) && NEAR(c.right, 0));
    double photo_h = 296 / aspect;
    CHECK(NEAR(c.top, (photo_h - 210) / 2) && NEAR(c.bottom, (photo_h - 210) / 2));
}

/* Sliding right takes from the right edge exactly what it gives the left. */
static void test_slide(void)
{
    PageSize p = page("half-letter");
    double aspect = 4.0 / 3.0;
    Placement f = placement_fill(aspect, &p);
    Crop before = placement_crop(f, aspect, &p);

    f.cx += 1.0 / p.h; /* one inch */
    Crop after = placement_crop(f, aspect, &p);
    CHECK(NEAR(after.right, before.right + 1));
    CHECK(NEAR(after.left, before.left - 1));
    CHECK(after.left < 0); /* bare paper now */
    CHECK(NEAR(after.top, 0) && NEAR(after.bottom, 0));

    /* The fold now cuts the photo one inch left of its middle. */
    Rect r = placement_rect(f, aspect, &p);
    CHECK(NEAR(p.w - r.x0, (r.x1 - r.x0) / 2 - 1));
}

static void test_zoom_keeps_anchor(void)
{
    PageSize p = page("half-letter");
    double aspect = 1.5;
    Placement a = {0.2, -0.1, 1.3};
    double ax = 0.35, ay = 0.15;
    /* Where the anchor sits inside the photo, as fractions. */
    double u = (ax - a.cx) / (a.height * aspect), v = (ay - a.cy) / a.height;

    Placement b = placement_zoom(a, 1.7, ax, ay);
    CHECK(NEAR(b.height, 1.3 * 1.7));
    CHECK(NEAR((ax - b.cx) / (b.height * aspect), u));
    CHECK(NEAR((ay - b.cy) / b.height, v));

    CHECK(NEAR(placement_zoom(a, 1e6, 0, 0).height, PLACEMENT_MAX_HEIGHT));
    CHECK(NEAR(placement_zoom(a, 1e-6, 0, 0).height, PLACEMENT_MIN_HEIGHT));
    (void)p;
}

static void test_clamp(void)
{
    PageSize p = page("half-letter");
    double aspect = 4.0 / 3.0;
    Placement far = {50, -50, 1};
    Placement c = placement_clamp(far, aspect, &p);
    Rect r = placement_rect(c, aspect, &p);
    /* Still overlapping the spread at its right and top edges. */
    CHECK(r.x0 < 2 * p.w && r.x0 > 2 * p.w - 0.11 * p.h);
    CHECK(r.y1 > 0 && r.y1 < 0.11 * p.h);

    Placement fine = {0.4, 0.2, 1.5};
    Placement same = placement_clamp(fine, aspect, &p);
    CHECK(NEAR(same.cx, fine.cx) && NEAR(same.cy, fine.cy) && NEAR(same.height, fine.height));
}

static void test_snap(void)
{
    PageSize p = page("half-letter");
    double aspect = 4.0 / 3.0;
    Placement f = placement_fill(aspect, &p);
    double over = placement_crop(f, aspect, &p).left;

    /* 0.05 in short of flush on the left: pulled flush. */
    Placement near = f;
    near.cx += (over - 0.05) / p.h;
    Crop c = placement_crop(placement_snap(near, aspect, &p, 0.08, 0.08, NULL), aspect, &p);
    CHECK(NEAR(c.left, 0) && NEAR(c.right, 2 * over));

    /* Same on the right, from the bare-paper side. */
    near = f;
    near.cx -= (over + 0.05) / p.h;
    c = placement_crop(placement_snap(near, aspect, &p, 0.08, 0.08, NULL), aspect, &p);
    CHECK(NEAR(c.right, 0) && NEAR(c.left, 2 * over));

    /* Out of reach, or on an axis not asked for: left alone. */
    Placement far = f;
    far.cx += 1.0 / p.h;
    far.cy += 0.05 / p.h;
    Placement s = placement_snap(far, aspect, &p, 0.08, 0, NULL);
    CHECK(NEAR(s.cx, far.cx) && NEAR(s.cy, far.cy));
    s = placement_snap(far, aspect, &p, 0.08, 0.08, NULL);
    CHECK(NEAR(s.cx, far.cx) && NEAR(s.cy, 0));
}

/* From Fill spread, pulling the photo down by d crops d off the bottom and
 * nothing off the top, whose reading stays at zero; the sides don't change. */
static void test_trims_vertical(void)
{
    PageSize p = page("half-letter");
    double aspect = 4.0 / 3.0;
    Placement f = placement_fill(aspect, &p);
    Rect r = placement_rect(f, aspect, &p);
    double width = r.x1 - r.x0, height = r.y1 - r.y0;
    SpreadTrims at_fill = placement_trims(f, aspect, &p);

    CHECK(at_fill.top.cropped == 0 && at_fill.top.bare == 0 && at_fill.top.share == 0);
    CHECK(at_fill.bottom.cropped == 0 && at_fill.bottom.bare == 0 && at_fill.bottom.share == 0);
    CHECK(NEAR(at_fill.left.share, at_fill.left.cropped / width));

    double last = 0;
    for (double d = 0.5; d <= 3.0; d += 0.5) {
        Placement down = f;
        down.cy += d / p.h;
        SpreadTrims t = placement_trims(down, aspect, &p);
        CHECK(t.top.cropped == 0 && t.top.share == 0 && NEAR(t.top.bare, d));
        CHECK(NEAR(t.bottom.cropped, d) && t.bottom.bare == 0 && t.bottom.cropped > last);
        CHECK(NEAR(t.bottom.share, d / height));
        CHECK(NEAR(t.left.cropped, at_fill.left.cropped) && NEAR(t.left.share, at_fill.left.share));
        CHECK(NEAR(t.right.cropped, at_fill.right.cropped));
        last = t.bottom.cropped;
    }

    /* Pulled up instead, it is the top that loses photo. */
    Placement up = f;
    up.cy -= 1.5 / p.h;
    SpreadTrims t = placement_trims(up, aspect, &p);
    CHECK(NEAR(t.top.cropped, 1.5) && NEAR(t.top.share, 1.5 / height) && t.top.bare == 0);
    CHECK(t.bottom.cropped == 0 && NEAR(t.bottom.bare, 1.5));

    /* A photo larger than the spread still covers the top after a small pull
     * down: less is cropped there, and no paper shows. */
    Placement big = placement_zoom(f, 1.5, 0, 0);
    double h2 = height * 1.5, over = (h2 - p.h) / 2;
    big.cy += 1.0 / p.h;
    t = placement_trims(big, aspect, &p);
    CHECK(NEAR(t.top.cropped, over - 1) && t.top.bare == 0);
    CHECK(NEAR(t.bottom.cropped, over + 1) && NEAR(t.bottom.share, (over + 1) / h2));
    big.cy += over / p.h; /* now 1 in of paper shows at the top */
    t = placement_trims(big, aspect, &p);
    CHECK(t.top.cropped == 0 && t.top.share == 0 && NEAR(t.top.bare, 1));
}

static int shown_percent(double share)
{
    char buf[16];
    share_format(buf, sizeof buf, share);
    return !strcmp(buf, "under 1%") ? 1 : atoi(buf);
}

/* Each share is measured along the axis its edge trims, so opposite edges
 * can never claim more than the whole photo between them. A tall photo is
 * the telling case: its height is well over its width. */
static void test_shares_use_their_own_axis(void)
{
    PageSize p = page("a5");
    double aspect = 300.0 / 480.0;
    Placement f = placement_fill(aspect, &p);
    Rect r = placement_rect(f, aspect, &p);
    double width = r.x1 - r.x0, height = r.y1 - r.y0;
    CHECK(NEAR(width, 296) && NEAR(height, 473.6));

    /* At Fill spread 131.8 mm hangs off top and bottom alike: 28% of the
     * height each. Against the width that would have been 45%. */
    SpreadTrims t = placement_trims(f, aspect, &p);
    CHECK(NEAR(t.top.cropped, 131.8) && NEAR(t.top.share, 131.8 / 473.6));
    CHECK(NEAR(t.bottom.share, t.top.share) && shown_percent(t.top.share) == 28);
    CHECK(t.left.share == 0 && t.right.share == 0);

    /* Crown off the top, then down until the chin is off the bottom, at
     * several sizes and with the photo pushed as far as it will go. */
    for (double zoom = 0.4; zoom <= 8; zoom *= 1.7) {
        for (double cy = -9; cy <= 9; cy += 0.05) {
            for (double cx = -4; cx <= 4; cx += 2) {
                Placement q = placement_zoom(f, zoom, 0, 0);
                q.cx = cx;
                q.cy = cy;
                q = placement_clamp(q, aspect, &p);
                t = placement_trims(q, aspect, &p);
                Rect qr = placement_rect(q, aspect, &p);
                double w = qr.x1 - qr.x0, h = qr.y1 - qr.y0;

                CHECK(t.top.share + t.bottom.share <= 1);
                CHECK(t.left.share + t.right.share <= 1);
                CHECK(shown_percent(t.top.share) + shown_percent(t.bottom.share) <= 100);
                CHECK(shown_percent(t.left.share) + shown_percent(t.right.share) <= 100);
                CHECK(NEAR(t.top.share * h, t.top.cropped));
                CHECK(NEAR(t.bottom.share * h, t.bottom.cropped));
                CHECK(NEAR(t.left.share * w, t.left.cropped));
                CHECK(NEAR(t.right.share * w, t.right.cropped));
            }
        }
    }
}

static void test_edge_trim_rounding(void)
{
    PageSize in = page("half-letter");
    EdgeTrim t = edge_trim(0.004, 10, &in);
    CHECK(t.cropped == 0 && t.bare == 0 && t.share == 0);
    t = edge_trim(-0.004, 10, &in);
    CHECK(t.cropped == 0 && t.bare == 0 && t.share == 0);

    char buf[16];
    share_format(buf, sizeof buf, 0);
    CHECK(!strcmp(buf, "0%"));
    share_format(buf, sizeof buf, 0.004);
    CHECK(!strcmp(buf, "under 1%"));
    share_format(buf, sizeof buf, 0.126);
    CHECK(!strcmp(buf, "13%"));
    share_format(buf, sizeof buf, 1.2);
    CHECK(!strcmp(buf, "120%"));
}

/* Two files of one shape open identically however many pixels they hold:
 * only the resolution at the placed size tells them apart. */
static void test_pixel_count_moves_only_resolution(void)
{
    PageSize p = page("a5");
    Placement small = placement_fill(300.0 / 480.0, &p), large = placement_fill(3000.0 / 4800.0, &p);
    CHECK(small.cx == 0 && small.cy == 0 && large.cx == 0 && large.cy == 0);
    CHECK(small.height == large.height);

    SpreadTrims a = placement_trims(small, 300.0 / 480.0, &p);
    SpreadTrims b = placement_trims(large, 3000.0 / 4800.0, &p);
    CHECK(a.left.cropped == 0 && a.right.cropped == 0 && a.left.bare == 0 && a.right.bare == 0);
    CHECK(shown_percent(a.top.share) == 28 && shown_percent(a.bottom.share) == 28);
    CHECK(a.top.cropped == b.top.cropped && a.bottom.cropped == b.bottom.cropped);
    CHECK(a.top.share == b.top.share && a.bottom.share == b.bottom.share);
    CHECK(a.left.cropped == b.left.cropped && a.right.cropped == b.right.cropped);

    /* 300 px across the 296 mm of an A5 spread. */
    double ppi = placement_ppi(small, 300.0 / 480.0, 300, &p);
    CHECK(NEAR(ppi, 300 / (296 / 25.4)));
    char buf[32];
    ppi_format(buf, sizeof buf, ppi);
    CHECK(!strcmp(buf, "26 ppi"));
    ppi_format(buf, sizeof buf, placement_ppi(large, 3000.0 / 4800.0, 3000, &p));
    CHECK(!strcmp(buf, "257 ppi"));

    /* Twice the size on the page is half the resolution, wherever it sits. */
    Placement doubled = placement_zoom(small, 2, 0.3, -0.2);
    CHECK(NEAR(placement_ppi(doubled, 300.0 / 480.0, 300, &p), ppi / 2));
    Placement moved = small;
    moved.cx += 0.4;
    moved.cy -= 0.3;
    CHECK(NEAR(placement_ppi(moved, 300.0 / 480.0, 300, &p), ppi));
    ppi_format(buf, sizeof buf, placement_ppi(placement_zoom(small, 4, 0, 0), 300.0 / 480.0, 300, &p));
    CHECK(!strcmp(buf, "6.4 ppi"));

    /* Only the small file is too coarse for the size it opens at. */
    CHECK(ppi_is_low(ppi));
    CHECK(!ppi_is_low(placement_ppi(large, 3000.0 / 4800.0, 3000, &p)));
    /* Enlarged past 150 ppi, the large one is too. */
    Placement enlarged = placement_zoom(large, 1.8, 0, 0);
    CHECK(ppi_is_low(placement_ppi(enlarged, 3000.0 / 4800.0, 3000, &p)));

    /* Inch pages need no conversion: 1100 px across an 11 in spread. */
    PageSize hl = page("half-letter");
    Placement f = placement_fill(0.5, &hl);
    CHECK(NEAR(placement_ppi(f, 0.5, 1100, &hl), 100));
}

/* The warning follows the figure on screen: whatever reads below 150. */
static void test_low_resolution_threshold(void)
{
    char buf[32];
    CHECK(ppi_is_low(149.4));
    ppi_format(buf, sizeof buf, 149.4);
    CHECK(!strcmp(buf, "149 ppi"));
    CHECK(!ppi_is_low(149.6));
    ppi_format(buf, sizeof buf, 149.6);
    CHECK(!strcmp(buf, "150 ppi"));
    CHECK(!ppi_is_low(150) && !ppi_is_low(300));
    CHECK(ppi_is_low(26) && ppi_is_low(6.4));

    /* The fixture, 640 px across the 11.33 in it fills on half letter. */
    PageSize hl = page("half-letter");
    Placement f = placement_fill(640.0 / 480.0, &hl);
    double ppi = placement_ppi(f, 640.0 / 480.0, 640, &hl);
    ppi_format(buf, sizeof buf, ppi);
    CHECK(!strcmp(buf, "56 ppi") && ppi_is_low(ppi));

    /* Sliding the photo leaves it alone; only its size on the page counts. */
    f.cx += 1.9 / hl.h;
    CHECK(NEAR(placement_ppi(f, 640.0 / 480.0, 640, &hl), ppi));
}

/* Dragged away from Fill spread and back to within reach, the photo's
 * centre catches the fold and the two sides read alike again. */
static void test_centre_catches_fold(void)
{
    const char *sizes[] = {"half-letter", "a5", "quarter-letter"};
    double aspect = 640.0 / 480.0;
    for (int i = 0; i < 3; i++) {
        PageSize p = page(sizes[i]);
        Placement f = placement_fill(aspect, &p);
        SpreadTrims at_fill = placement_trims(f, aspect, &p);
        double reach = p.w / 70; /* about 5 px in the default window */

        for (double off = -0.9; off <= 0.9; off += 0.3) {
            if (fabs(off) < 0.1)
                continue;
            Placement back = f;
            back.cx += 37 * reach / p.h; /* away */
            back.cx = f.cx + off * reach / p.h; /* and nearly back */
            back.cy += 0.21;

            Catch caught;
            Placement s = placement_snap(back, aspect, &p, reach, 0, &caught);
            CHECK(caught == CATCH_FOLD_CENTRE);
            CHECK(s.cx == 0 && s.cy == back.cy);
            SpreadTrims t = placement_trims(s, aspect, &p);
            CHECK(t.left.cropped == t.right.cropped && t.left.bare == t.right.bare);
            CHECK(t.left.share == t.right.share);
            CHECK(t.left.cropped == at_fill.left.cropped && t.right.cropped == at_fill.right.cropped);

            /* With catching suspended it stays the hair off it was left. */
            Placement loose = placement_snap(back, aspect, &p, 0, 0, &caught);
            CHECK(caught == CATCH_NONE && loose.cx == back.cx && loose.cy == back.cy);
            t = placement_trims(loose, aspect, &p);
            CHECK(!NEAR(t.left.cropped - t.left.bare, t.right.cropped - t.right.bare));
        }
    }
}

/* Shrunk to just wider than one page and slid left until its right edge
 * catches the fold, the photo sits on the left page: the right page is all
 * bare paper and the left trim is only the sliver that hangs off. */
static void test_edge_catches_fold(void)
{
    PageSize p = page("half-letter");
    double aspect = 640.0 / 480.0;
    Placement f = placement_zoom(placement_fill(aspect, &p), pow(1.08, -9), 0, 0);
    Rect r = placement_rect(f, aspect, &p);
    double width = r.x1 - r.x0, sliver = width - p.w;
    CHECK(sliver > 0 && sliver < 0.2);

    Placement near = f;
    near.cx -= (width / 2 - 0.05) / p.h; /* right edge 0.05 in right of the fold */
    Catch caught;
    Placement s = placement_snap(near, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_RIGHT_EDGE);
    r = placement_rect(s, aspect, &p);
    CHECK(NEAR(r.x1, p.w));

    SpreadTrims t = placement_trims(s, aspect, &p);
    CHECK(NEAR(t.left.cropped, sliver) && t.left.bare == 0);
    CHECK(NEAR(t.left.share, sliver / width));
    CHECK(t.right.cropped == 0 && NEAR(t.right.bare, p.w));

    /* And the other way round, onto the right page. */
    near = f;
    near.cx += (width / 2 + 0.05) / p.h;
    s = placement_snap(near, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_LEFT_EDGE);
    t = placement_trims(s, aspect, &p);
    CHECK(NEAR(t.right.cropped, sliver) && t.left.cropped == 0 && NEAR(t.left.bare, p.w));

    /* Out of reach of everything: nothing takes. */
    near = f;
    near.cx -= 0.15;
    s = placement_snap(near, aspect, &p, 0.08, 0.08, &caught);
    CHECK(caught == CATCH_NONE && s.cx == near.cx);
}

/* The nearest line wins; of two equally near, the fold beats a paper edge
 * and the photo's centre beats its edge. */
static void test_catch_precedence(void)
{
    PageSize p = page("half-letter");
    Catch caught;

    /* A photo 0.06 in wider than the spread: its centre is within reach of
     * the fold and its left edge within reach of the paper's left edge. */
    double aspect = 11.06 / 8.5;
    Placement f = placement_fill(aspect, &p);
    Placement q = f;
    q.cx = 0.01 / p.h; /* 0.01 from centred, 0.02 from flush left */
    Placement s = placement_snap(q, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_CENTRE && s.cx == 0);
    q.cx = 0.02 / p.h; /* 0.02 from centred, 0.01 from flush left */
    s = placement_snap(q, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_PAPER_LEFT && NEAR(placement_crop(s, aspect, &p).left, 0));
    q.cx = 0.015 / p.h; /* equally near: the fold */
    s = placement_snap(q, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_CENTRE && s.cx == 0);

    /* A photo exactly as wide as the spread is centred and flush at once;
     * it is the fold that reports the catch. */
    PageSize a5 = page("a5");
    f = placement_fill(640.0 / 480.0, &a5);
    s = placement_snap(f, 640.0 / 480.0, &a5, 2, 0, &caught);
    CHECK(caught == CATCH_FOLD_CENTRE && s.cx == 0);
    Crop c = placement_crop(s, 640.0 / 480.0, &a5);
    CHECK(NEAR(c.left, 0) && NEAR(c.right, 0));

    /* A sliver of a photo, 0.1 in wide, so that its centre and an edge are
     * both within reach of the fold. */
    aspect = 0.1 / 8.5;
    Placement thin = {0, 0, 1};
    thin.cx = 0.02 / p.h; /* centre 0.02 off, left edge 0.03 off the other way */
    s = placement_snap(thin, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_CENTRE);
    thin.cx = 0.04 / p.h; /* centre 0.04 off, left edge 0.01 */
    s = placement_snap(thin, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_LEFT_EDGE && NEAR(placement_rect(s, aspect, &p).x0, p.w));
    thin.cx = 0.025 / p.h; /* equally near: the centre */
    s = placement_snap(thin, aspect, &p, 0.08, 0, &caught);
    CHECK(caught == CATCH_FOLD_CENTRE && s.cx == 0);
}

static void test_lengths(void)
{
    PageSize in = page("half-letter"), mm = page("a5");
    char buf[32];
    length_format(buf, sizeof buf, 1.166666, &in);
    CHECK(!strcmp(buf, "1.17 in"));
    length_format(buf, sizeof buf, -0.4, &in);
    CHECK(!strcmp(buf, "0.40 in"));
    length_format(buf, sizeof buf, 12.4, &mm);
    CHECK(!strcmp(buf, "12 mm"));

    CHECK(length_is_flush(0.004, &in) && length_is_flush(-0.004, &in));
    CHECK(!length_is_flush(0.006, &in));
    CHECK(length_is_flush(0.4, &mm) && !length_is_flush(-0.6, &mm));
}

int main(void)
{
    test_page_sizes();
    test_fill_wide_photo();
    test_fill_tall_photo();
    test_slide();
    test_zoom_keeps_anchor();
    test_clamp();
    test_snap();
    test_centre_catches_fold();
    test_edge_catches_fold();
    test_catch_precedence();
    test_trims_vertical();
    test_shares_use_their_own_axis();
    test_pixel_count_moves_only_resolution();
    test_low_resolution_threshold();
    test_edge_trim_rounding();
    test_lengths();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("layout: all checks passed\n");
    return 0;
}
