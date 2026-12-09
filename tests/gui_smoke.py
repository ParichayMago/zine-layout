"""Drive build/zine-desk with xdotool and check what it draws.

Run through tests/gui_smoke.sh, which supplies the X display.
"""
import os
import subprocess
import sys
import tempfile
import time

import gi

gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf  # noqa: E402

PAPER = (251, 250, 246)
DESK = (37, 38, 42)
STRIP = (26, 27, 30)
CROPPED = (255, 179, 66)


def xdo(*args):
    return subprocess.run(["xdotool", *map(str, args)], check=True,
                          capture_output=True, text=True).stdout


def is_paper(pixel):
    return all(abs(pixel[c] - PAPER[c]) <= 1 for c in range(3))


def screenshot(path):
    time.sleep(0.4)
    subprocess.run(["scrot", "-o", path], check=True)
    pb = GdkPixbuf.Pixbuf.new_from_file(path)
    px, stride, n = pb.get_pixels(), pb.get_rowstride(), pb.get_n_channels()
    return lambda x, y: px[y * stride + x * n:y * stride + x * n + 3], pb.get_width(), pb.get_height()


def bare_paper_run(shot_path, y):
    """Length of bare paper, in pixels, along screen row y."""
    at, width, _ = screenshot(shot_path)
    return sum(is_paper(at(x, y)) for x in range(width))


def bare_paper_rise(shot_path, x):
    """Length of bare paper, in pixels, down screen column x."""
    at, _, height = screenshot(shot_path)
    return sum(is_paper(at(x, y)) for y in range(height))


def empty_desk(shot_path, x, cy):
    """Rows of empty desk above and below screen row cy, down column x."""
    at, _, height = screenshot(shot_path)
    rows = [y for y in range(height) if tuple(at(x, y)) == DESK]
    return sum(y < cy for y in rows), sum(y > cy for y in rows)


def drag(x0, y0, dx):
    xdo("mousemove", x0, y0, "mousedown", 1)
    for step in range(1, 11):
        xdo("mousemove", x0 + dx * step // 10, y0)
        time.sleep(0.02)
    xdo("mouseup", 1)


class Desk:
    """The app, running, with one file open."""

    def __init__(self, *args):
        self.args = args

    def __enter__(self):
        env = dict(os.environ, GTK_THEME="Adwaita:dark", GDK_SCALE="1")
        self.app = subprocess.Popen(["build/zine-desk", *self.args], env=env,
                                    stderr=subprocess.DEVNULL)
        win = ""
        for _ in range(100):
            found = subprocess.run(
                ["xdotool", "search", "--onlyvisible", "--class", "zine-desk"],
                capture_output=True, text=True).stdout.split()
            if found:
                win = found[0]
                break
            time.sleep(0.1)
        if not win:
            self.__exit__()
            raise AssertionError("the window never appeared")
        time.sleep(0.8)
        self.win = win
        geo = dict(line.split("=") for line in xdo("getwindowgeometry", "--shell", win).split())
        self.x0, self.y0, self.width = int(geo["X"]), int(geo["Y"]), int(geo["WIDTH"])
        self.cx = self.x0 + self.width // 2
        self.cy = self.y0 + int(geo["HEIGHT"]) // 2
        return self

    def __exit__(self, *exc):
        if self.app.poll() is None:
            self.app.kill()
            self.app.wait()

    def quit(self):
        xdo("key", "ctrl+q")
        assert self.app.wait(timeout=5) == 0, "the app should quit cleanly on Ctrl+Q"


def is_warning(pixel):
    return pixel[0] > 200 and pixel[1] < 140 and pixel[2] < 140


def is_caught(pixel):
    return pixel[0] < 140 and pixel[1] > 230 and 150 < pixel[2] < 220


def is_cropped(pixel):
    return abs(pixel[0] - CROPPED[0]) < 8 and abs(pixel[1] - CROPPED[1]) < 8 and pixel[2] < 100


class Strip:
    """The readout strip as it appears in a screenshot. A rule across its
    full width parts the four edge readings from the file line under them.
    The same screenshot says whether the fold is lit up as a catch."""

    def __init__(self, desk, shot_path):
        x0, width = desk.x0, desk.width
        at, _, height = screenshot(shot_path)
        rows = [y for y in range(height) if tuple(at(x0 + 12, y)) == STRIP]
        assert len(rows) > 60, "the readout strip wasn't found"
        self.top, self.bottom = rows[0], rows[-1]
        gaps = [y for y in range(self.top, self.bottom) if y not in rows]
        assert len(gaps) == 1, f"expected one rule across the strip, found {len(gaps)}"
        self.rule = gaps[0]

        def band(first, last):
            return [bytes(at(x, y)) for y in range(first, last) for x in range(x0, x0 + width)]

        self.edges = band(self.top, self.rule)
        self.file = band(self.rule + 1, self.bottom + 1)
        self.rows = (self.top, self.rule, self.bottom)
        self.fold_lit = any(
            sum(is_caught(at(x, y)) for y in range(desk.cy - 150, desk.cy + 150)) > 250
            for x in range(desk.cx - 4, desk.cx + 5))
        self.at = at


def spread_geometry(desk, shot_path):
    """How much of one row and one column is bare paper, and how much of
    that column is empty desk above and below the middle."""
    at, _, height = screenshot(shot_path)
    col = desk.cx + 100
    return (sum(is_paper(at(x, desk.cy)) for x in range(desk.x0, desk.x0 + desk.width)),
            sum(is_paper(at(col, y)) for y in range(height)),
            *empty_desk(shot_path, col, desk.cy))


def check_strip(tmp):
    """Everything is read from the strip. A 300 x 480 portrait and the same
    picture at 3000 x 4800 open with identical edge readings, since only the
    aspect ratio may decide the crop; the file line tells them apart, and
    flags the one too coarse for the size it is placed at."""
    small = GdkPixbuf.Pixbuf.new_from_file("fixtures/portrait.png").new_subpixbuf(170, 0, 300, 480)
    small_path, large_path = os.path.join(tmp, "small.png"), os.path.join(tmp, "large.png")
    long_path = os.path.join(tmp, "a portrait with a great deal to say for itself, " * 4 + ".png")
    small.savev(small_path, "png", [], [])
    small.savev(long_path, "png", [], [])
    small.scale_simple(3000, 4800, GdkPixbuf.InterpType.BILINEAR).savev(large_path, "png", [], [])
    shot = os.path.join(tmp, "strip.png")

    with Desk("--page", "a5", small_path) as desk:
        small_strip = Strip(desk, shot)
        small_geometry = spread_geometry(desk, shot)
        desk.quit()

    with Desk("--page", "a5", large_path) as desk:
        large_strip = Strip(desk, shot)
        large_geometry = spread_geometry(desk, shot)

        assert any(is_cropped(p) for p in small_strip.edges), "expected a cropped amount"
        assert small_strip.edges == large_strip.edges, "the two files opened with different trims"
        assert small_geometry == large_geometry, (
            f"the two files opened in different places: {small_geometry} and {large_geometry}")
        paper_across, paper_down, above, below = small_geometry
        assert paper_across == 0 and paper_down == 0, "a portrait should cover the spread at first"
        assert above == below == 0, "a tall portrait should hang over the top and bottom alike"

        # 26 ppi against 257: only the first is a warning, and only on the file line.
        assert small_strip.file != large_strip.file, "the file line should tell the files apart"
        assert any(is_warning(p) for p in small_strip.file), "26 ppi should read as a warning"
        assert not any(is_warning(p) for p in large_strip.file), "257 ppi should not"
        assert not any(is_warning(p) for p in small_strip.edges), "no warning among the trims"

        # Enlarged by 1.08^8 the large file drops to 139 ppi, and says so.
        xdo("mousemove", desk.cx, desk.cy)
        for _ in range(8):
            xdo("click", 4)
        enlarged = Strip(desk, shot)
        assert any(is_warning(p) for p in enlarged.file), "139 ppi should read as a warning"
        assert enlarged.rows == large_strip.rows, "the strip moved when the photo was resized"
        desk.quit()

    # A filename far too long for its place changes nothing else in the strip.
    with Desk("--page", "a5", long_path) as desk:
        long_strip = Strip(desk, shot)
        assert long_strip.rows == small_strip.rows, "a long filename moved the strip"
        assert long_strip.edges == small_strip.edges, "a long filename disturbed the edge readings"
        assert any(is_warning(p) for p in long_strip.file), "a long filename pushed out the ppi"
        desk.quit()


def slide(x0, x1, y):
    """Move the pointer along row y from x0 to x1, a few pixels at a time."""
    step = 3 if x1 > x0 else -3
    for x in [*range(x0 + step, x1, step), x1]:
        xdo("mousemove", x, y)
        time.sleep(0.01)


def check_centre_catches_fold(tmp):
    """From Fill spread, dragged away and nearly back, the photo's centre
    catches the fold: the fold lights up and the readings return to exactly
    what they were, left equal to right. Alt lets go of it."""
    shot = os.path.join(tmp, "catch.png")
    for page in ("half-letter", "a5", "quarter-letter"):
        with Desk("--page", page, "fixtures/portrait.png") as desk:
            cx, cy = desk.cx, desk.cy
            at_fill = Strip(desk, shot)
            assert not at_fill.fold_lit, "the fold should only light up during a drag"

            xdo("mousemove", cx, cy, "mousedown", 1)
            slide(cx, cx + 150, cy)
            away = Strip(desk, shot)
            assert not away.fold_lit and away.edges != at_fill.edges, f"{page}: the photo didn't move"

            slide(cx + 150, cx + 3, cy)
            caught = Strip(desk, shot)
            assert caught.fold_lit, f"{page}: the fold didn't light up 3px from centred"
            assert caught.edges == at_fill.edges, f"{page}: the centre didn't catch the fold"

            xdo("keydown", "alt")
            loose = Strip(desk, shot)
            assert not loose.fold_lit, f"{page}: Alt should let go of the fold"
            assert loose.edges != at_fill.edges, f"{page}: Alt should leave the photo a hair off"
            xdo("keyup", "alt")
            assert Strip(desk, shot).fold_lit, f"{page}: letting go of Alt should catch again"

            xdo("mouseup", 1)
            released = Strip(desk, shot)
            assert not released.fold_lit, f"{page}: the fold stayed lit after the drag"
            assert released.edges == at_fill.edges, f"{page}: the photo moved on release"
            desk.quit()


def check_edge_catches_fold(tmp):
    """Shrunk to just wider than one page and dragged left, the photo's right
    edge catches the fold: it sits on the left page with a sliver hanging off
    the left edge and the right page bare. Dragged on until its left edge
    catches the paper's edge instead, the fold stays unlit."""
    shot = os.path.join(tmp, "edge.png")
    with Desk("fixtures/portrait.png") as desk:
        cx, cy = desk.cx, desk.cy
        xdo("mousemove", cx, cy)
        for _ in range(9):
            xdo("click", 5)
        at = Strip(desk, shot).at
        paper = [x for x in range(desk.x0, desk.x0 + desk.width) if is_paper(at(x, cy))]
        left, right = paper[0], paper[-1]
        fold = (left + right + 1) // 2
        page = fold - left
        photo_right = right - sum(x > cx + 30 for x in paper)
        photo_left = left + sum(x < cx - 30 for x in paper)
        width = photo_right - photo_left + 1
        assert page < width < page + 20, f"expected a photo just wider than a {page}px page: {width}"
        to_fold = photo_right + 1 - fold

        def is_shaded_paper(pixel):
            return pixel[0] > 150 and max(pixel) - min(pixel) < 12

        xdo("mousedown", 1)
        slide(cx, cx - to_fold + 3, cy)
        caught = Strip(desk, shot)
        assert caught.fold_lit, "the fold didn't light up with the right edge 3px away"
        at = caught.at
        assert all(is_paper(at(x, cy)) for x in range(fold + 25, right + 1)), (
            "the right page should be bare")
        assert all(is_shaded_paper(at(x, cy)) for x in range(fold + 2, fold + 25)), (
            "the photo runs past the fold")
        assert not any(is_paper(at(x, cy)) for x in range(left, fold - 25)), (
            "the photo should cover the left page")
        sliver = sum(tuple(at(x, cy)) != DESK for x in range(left - 30, left))
        assert abs(sliver - (width - page)) <= 1, (
            f"{sliver}px hangs off the left edge, expected {width - page}")

        slide(cx - to_fold + 3, cx - to_fold + 3 + sliver - 6, cy)
        flush = Strip(desk, shot)
        assert not flush.fold_lit, "a paper-edge catch should leave the fold unlit"
        at = flush.at
        assert all(tuple(at(x, cy)) == DESK for x in range(left - 30, left - 6)), (
            "the left edge should have caught the paper's edge")
        assert not is_paper(at(left + 1, cy)), "the left edge should have caught the paper's edge"
        xdo("mouseup", 1)
        desk.quit()


def check_page_is_clear(tmp):
    """Nothing is drawn on the paper but the photo and the fold. A flat grey
    photo makes that plain: every pixel of the spread is that grey, apart
    from the shading down the gutter."""
    grey = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 660, 400)
    grey.fill(0x808080FF)
    path = os.path.join(tmp, "grey.png")
    grey.savev(path, "png", [], [])

    with Desk(path) as desk:
        shot = os.path.join(tmp, "grey-shot.png")
        strip = Strip(desk, shot)
        at, _, _ = screenshot(shot)
        is_grey = lambda x, y: tuple(at(x, y)) == (128, 128, 128)
        xs = range(desk.x0 + 10, desk.x0 + desk.width - 10)
        ys = range(desk.y0 + 60, strip.top)
        rows = [y for y in ys if sum(is_grey(x, y) for x in xs) > 200]
        assert len(rows) > 300, "the spread wasn't found"
        cols = [x for x in xs if sum(is_grey(x, y) for y in rows) > 100]
        left, right, top, bottom = cols[0], cols[-1], rows[0], rows[-1]
        aspect = (right - left + 1) / (bottom - top + 1)
        assert abs(aspect - 11 / 8.5) < 0.01, f"expected a half-letter spread, got {aspect:.3f}"

        fold = (left + right + 1) // 2
        marked = sum(not is_grey(x, y)
                     for y in range(top, bottom + 1) for x in range(left, right + 1)
                     if abs(x - fold) > 24)
        assert marked == 0, f"{marked} pixels of the page carry something other than the photo"
        desk.quit()


def main():
    with tempfile.TemporaryDirectory() as tmp:
        check_strip(tmp)
        check_page_is_clear(tmp)
        check_centre_catches_fold(tmp)
        check_edge_catches_fold(tmp)

    with Desk("fixtures/portrait.png") as desk:
        cx, cy = desk.cx, desk.cy

        with tempfile.TemporaryDirectory() as tmp:
            shot = os.path.join(tmp, "shot.png")

            assert bare_paper_run(shot, cy) == 0, "the photo should cover the spread at first"
            at_fill = Strip(desk, shot)

            drag(cx, cy, 150)
            first = bare_paper_run(shot, cy)
            assert 100 < first < 150, f"sliding right should bare the left page edge, got {first}px"

            # With the face clear of the fold, the strip has the trims and the
            # resolution together. Sliding changes the first and not the second.
            slid = Strip(desk, shot)
            assert slid.rows == at_fill.rows, "the strip moved when the photo was slid"
            assert slid.edges != at_fill.edges, "sliding should change the edge readings"
            assert slid.file == at_fill.file, "sliding should leave the file line alone"
            assert any(is_cropped(p) for p in slid.edges), "expected a cropped amount"
            assert any(is_warning(p) for p in slid.file), "56 ppi should read as a warning"

            drag(cx, cy, 60)
            second = bare_paper_run(shot, cy)
            assert abs(second - first - 60) <= 1, (
                f"the photo should follow the pointer: {first}px then {second}px")

            # Shift-drag mostly sideways: the photo moves across but not down.
            xdo("keydown", "shift")
            xdo("mousemove", cx, cy, "mousedown", 1)
            xdo("mousemove", cx - 30, cy + 25)
            xdo("mouseup", 1, "keyup", "shift")
            third = bare_paper_run(shot, cy)
            assert abs(third - second + 30) <= 1, f"shift-drag moved {second - third}px, not 30"
            assert bare_paper_rise(shot, cx + 100) == 0, "shift-drag let the photo drift down"

            # The same drag without Shift does pull it down.
            xdo("mousemove", cx, cy, "mousedown", 1)
            xdo("mousemove", cx, cy + 25)
            xdo("mouseup", 1)
            assert bare_paper_rise(shot, cx + 100) == 25, "a free drag should move the photo down"

            xdo("mousemove", cx, cy, "key", "0")
            assert bare_paper_run(shot, cy) == 0, "0 should fill the spread again"

            # Pulled down, the photo leaves paper bare at the top and hangs,
            # dimmed, over the desk below the bottom edge; pulled up, above.
            col = cx + 100
            above, below = empty_desk(shot, col, cy)
            assert above > 50 and below > 50, "expected empty desk above and below the spread"

            xdo("mousemove", cx, cy, "mousedown", 1)
            xdo("mousemove", cx, cy + 30, "mousemove", cx, cy + 60)
            xdo("mouseup", 1)
            assert bare_paper_rise(shot, col) == 60, "pulling down 60px should bare 60px at the top"
            now_above, now_below = empty_desk(shot, col, cy)
            assert now_above == above, "nothing should hang over the top edge"
            assert below - now_below >= 45, "the overhang should show below the paper"

            xdo("mousemove", cx, cy, "mousedown", 1)
            xdo("mousemove", cx, cy - 60, "mousemove", cx, cy - 120)
            xdo("mouseup", 1)
            # The photo's bottom edge can fall mid-pixel, blending one row.
            rise = bare_paper_rise(shot, col)
            assert 59 <= rise <= 60, f"pulling up should bare 60px at the bottom, got {rise}"
            now_above, now_below = empty_desk(shot, col, cy)
            assert above - now_above >= 45, "the overhang should show above the paper"
            assert now_below == below, "nothing should hang over the bottom edge"

            xdo("key", "0")

        desk.quit()
    print("gui smoke: all checks passed")


if __name__ == "__main__":
    try:
        main()
    except AssertionError as e:
        print(f"FAIL: {e}")
        sys.exit(1)
