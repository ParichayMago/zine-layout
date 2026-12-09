#include "layout.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const PageSize presets[] = {
    {"half-letter", "Half letter \xC2\xB7 5.5 \xC3\x97 8.5 in", 5.5, 8.5, "in"},
    {"a5", "A5 \xC2\xB7 148 \xC3\x97 210 mm", 148, 210, "mm"},
    {"quarter-letter", "Quarter letter \xC2\xB7 4.25 \xC3\x97 5.5 in", 4.25, 5.5, "in"},
    {"a6", "A6 \xC2\xB7 105 \xC3\x97 148 mm", 105, 148, "mm"},
};

const PageSize *page_presets(int *count)
{
    if (count)
        *count = (int)(sizeof presets / sizeof presets[0]);
    return presets;
}

static bool equal_nocase(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
    return *a == *b;
}

static const char *skip_space(const char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    return s;
}

bool page_size_parse(const char *spec, PageSize *out)
{
    if (!spec)
        return false;
    spec = skip_space(spec);

    for (size_t i = 0; i < sizeof presets / sizeof presets[0]; i++) {
        if (equal_nocase(spec, presets[i].id)) {
            *out = presets[i];
            return true;
        }
    }

    char *end;
    double w = strtod(spec, &end);
    if (end == spec)
        return false;
    end = (char *)skip_space(end);
    if (*end != 'x' && *end != 'X')
        return false;
    const char *rest = skip_space(end + 1);
    double h = strtod(rest, &end);
    if (end == rest)
        return false;
    const char *unit = skip_space(end);

    char u[8] = "";
    size_t n = 0;
    while (unit[n] && !isspace((unsigned char)unit[n]) && n < sizeof u - 1) {
        u[n] = (char)tolower((unsigned char)unit[n]);
        n++;
    }
    u[n] = '\0';
    if (*skip_space(unit + n) != '\0')
        return false;

    const char *canon;
    if (!strcmp(u, "in") || !strcmp(u, "inch") || !strcmp(u, "\"")) {
        canon = "in";
    } else if (!strcmp(u, "mm")) {
        canon = "mm";
    } else if (!strcmp(u, "cm")) {
        canon = "mm";
        w *= 10;
        h *= 10;
    } else {
        return false;
    }

    double limit = !strcmp(canon, "in") ? 100 : 2540;
    if (!(w > 0 && h > 0) || !isfinite(w) || !isfinite(h) || w > limit || h > limit)
        return false;
    if (w / h > 20 || h / w > 20)
        return false;

    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "custom");
    snprintf(out->label, sizeof out->label, "Custom \xC2\xB7 %g \xC3\x97 %g %s", w, h, canon);
    out->w = w;
    out->h = h;
    out->unit = canon;
    return true;
}

Placement placement_fill(double img_aspect, const PageSize *page)
{
    double spread_aspect = 2 * page->w / page->h;
    Placement p = {0, 0, 1};
    if (img_aspect < spread_aspect)
        p.height = spread_aspect / img_aspect;
    return p;
}

Rect placement_rect(Placement p, double img_aspect, const PageSize *page)
{
    double ph = p.height * page->h;
    double pw = ph * img_aspect;
    double cx = page->w + p.cx * page->h;
    double cy = page->h / 2 + p.cy * page->h;
    Rect r = {cx - pw / 2, cy - ph / 2, cx + pw / 2, cy + ph / 2};
    return r;
}

Crop placement_crop(Placement p, double img_aspect, const PageSize *page)
{
    Rect r = placement_rect(p, img_aspect, page);
    Crop c = {-r.x0, r.x1 - 2 * page->w, -r.y0, r.y1 - page->h};
    return c;
}

Placement placement_zoom(Placement p, double factor, double ax, double ay)
{
    double h = p.height * factor;
    if (h < PLACEMENT_MIN_HEIGHT)
        h = PLACEMENT_MIN_HEIGHT;
    if (h > PLACEMENT_MAX_HEIGHT)
        h = PLACEMENT_MAX_HEIGHT;
    double f = h / p.height;
    p.cx = ax + (p.cx - ax) * f;
    p.cy = ay + (p.cy - ay) * f;
    p.height = h;
    return p;
}

Placement placement_clamp(Placement p, double img_aspect, const PageSize *page)
{
    double half_h = p.height / 2;
    double half_w = half_h * img_aspect;
    double spread_half_w = page->w / page->h;
    double keep_x = fmin(0.1, half_w * 2);
    double keep_y = fmin(0.1, half_h * 2);

    double max_cx = spread_half_w + half_w - keep_x;
    double max_cy = 0.5 + half_h - keep_y;
    if (p.cx > max_cx)
        p.cx = max_cx;
    if (p.cx < -max_cx)
        p.cx = -max_cx;
    if (p.cy > max_cy)
        p.cy = max_cy;
    if (p.cy < -max_cy)
        p.cy = -max_cy;
    return p;
}

Placement placement_snap(Placement p, double img_aspect, const PageSize *page, double reach_x,
                         double reach_y, Catch *caught)
{
    Rect r = placement_rect(p, img_aspect, page);
    double half_w = p.height * img_aspect / 2, page_w = page->w / page->h;

    /* In Catch order. `shift` is how far the photo would move, in page
     * units; `cx` is where that puts it, given exactly so that a caught
     * photo reads the same however it got there. */
    const struct {
        Catch what;
        double shift, cx;
    } lines[] = {
        {CATCH_FOLD_CENTRE, -p.cx * page->h, 0},
        {CATCH_FOLD_LEFT_EDGE, page->w - r.x0, half_w},
        {CATCH_FOLD_RIGHT_EDGE, page->w - r.x1, -half_w},
        {CATCH_PAPER_LEFT, -r.x0, half_w - page_w},
        {CATCH_PAPER_RIGHT, 2 * page->w - r.x1, page_w - half_w},
    };
    /* A later line has to be nearer by more than rounding error to win:
     * a photo exactly as wide as the spread is centred and flush at once. */
    double slack = 1e-9 * page->h;
    Catch what = CATCH_NONE;
    double nearest = reach_x + slack;
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        if (fabs(lines[i].shift) < nearest - slack) {
            nearest = fabs(lines[i].shift);
            what = lines[i].what;
            p.cx = lines[i].cx;
        }
    }
    if (caught)
        *caught = what;

    Crop c = placement_crop(p, img_aspect, page);
    if (fabs(c.top) < reach_y && fabs(c.top) <= fabs(c.bottom))
        p.cy += c.top / page->h;
    else if (fabs(c.bottom) < reach_y)
        p.cy -= c.bottom / page->h;
    return p;
}

static int unit_decimals(const PageSize *page)
{
    return strcmp(page->unit, "in") == 0 ? 2 : 0;
}

bool length_is_flush(double v, const PageSize *page)
{
    return fabs(v) < 0.5 * pow(10, -unit_decimals(page));
}

void length_format(char *buf, size_t n, double v, const PageSize *page)
{
    snprintf(buf, n, "%.*f %s", unit_decimals(page), fabs(v), page->unit);
}

EdgeTrim edge_trim(double crop_amount, double photo_extent, const PageSize *page)
{
    EdgeTrim t = {0, 0, 0};
    if (length_is_flush(crop_amount, page))
        return t;
    if (crop_amount > 0) {
        t.cropped = crop_amount;
        t.share = crop_amount / photo_extent;
    } else {
        t.bare = -crop_amount;
    }
    return t;
}

SpreadTrims placement_trims(Placement p, double img_aspect, const PageSize *page)
{
    Rect r = placement_rect(p, img_aspect, page);
    Crop c = placement_crop(p, img_aspect, page);
    double width = r.x1 - r.x0, height = r.y1 - r.y0;
    SpreadTrims t = {
        edge_trim(c.left, width, page),
        edge_trim(c.right, width, page),
        edge_trim(c.top, height, page),
        edge_trim(c.bottom, height, page),
    };
    return t;
}

void share_format(char *buf, size_t n, double share)
{
    double pct = 100 * share;
    if (pct <= 0)
        snprintf(buf, n, "0%%");
    else if (pct < 0.5)
        snprintf(buf, n, "under 1%%");
    else
        snprintf(buf, n, "%.0f%%", pct);
}

double placement_ppi(Placement p, double img_aspect, int pixel_width, const PageSize *page)
{
    double width = p.height * page->h * img_aspect;
    double inches = strcmp(page->unit, "mm") == 0 ? width / 25.4 : width;
    return pixel_width / inches;
}

void ppi_format(char *buf, size_t n, double ppi)
{
    snprintf(buf, n, "%.*f ppi", ppi < 9.95 ? 1 : 0, ppi);
}

bool ppi_is_low(double ppi)
{
    return ppi < PPI_PRINTABLE - 0.5;
}
