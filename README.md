# Zine layout desk

First try: place one photograph across a two-page spread and move it so an important detail clears the fold. Later typography, flowing text, booklet order and print proofs.

fixtures/portrait.png is an original illustrated portrait suitable for checking the crop at the gutter. The app should also open an ordinary image supplied by the user.

## Run it

    make run                          # opens fixtures/portrait.png
    ./build/zine-desk my-photo.jpg    # or any JPEG, PNG, TIFF…
    ./build/zine-desk --page a5 my-photo.jpg

Needs GTK 3 and a C compiler. A photo can also be opened from the window (Open…, Ctrl+O) or dropped onto the spread.

## Using it

The photo starts centred and just large enough to cover both pages. The line down the middle is the fold.

| To | Do |
| --- | --- |
| Slide the photo | Drag it. Hold Shift to keep it level (or plumb), Alt to ignore catches. |
| Nudge it a pixel | Arrow keys; with Shift, ten pixels. |
| Resize it | Scroll over the point to keep still, or + and −. |
| Start over | Fill spread, or 0. |
| Change the page size | The menu beside Open…, or `--page`. |

Whatever hangs past the paper, on any side, stays visible but dimmed, so you can see what the trim takes.

The strip under the desk has one reading for each paper edge, always in the order left, top, bottom, right. Each gives how much of the photo lies beyond that edge, in inches or millimetres, and that amount as a share of the photo along the same direction: of its width for left and right, of its height for top and bottom. Each label names its base. An edge the photo doesn't run past reads zero; if the photo stops short of it, the reading also gives the width of bare paper left there. Orange brackets on the desk mark the cropped extents and blue ones the bare paper.

Under the four edges, a line gives the file's name, its pixel width and the resolution that works out to at the size the photo is placed, such as "300 px wide" and "26 ppi at this size". The ppi follows the photo as you resize it, and turns red below 150 ppi, where a print starts to look soft. The pixel width is the file's own, even when a very large photo is reduced for display. Nothing is drawn on the paper but the photo and the fold; a long filename is shortened in the middle rather than moving anything.

### Catches

While dragging, the photo catches on a line it comes within 5 pixels of:

- the fold, for the photo's centre or for either of its edges;
- the paper's left or right edge, for the photo's edge on that side;
- the paper's top or bottom edge, for the photo's edge on that side.

A catch on the fold shows on the fold itself, which lights up green for as long as the catch holds, with a diamond where the photo's centre took or an arrowhead on the caught edge, pointing into the photo. Paper-edge catches leave the fold as it is.

When more than one line is within reach, the nearest wins. Of two equally near, the fold beats a paper edge and the photo's centre beats its edge. A photo exactly as wide as the spread is centred and flush with both paper edges at once, and shows as a fold catch.

Hold Alt during a drag to suspend all catching and leave the photo a hair off; it takes effect the moment the key goes down or comes up. Many desktops use Alt-drag to move windows, so press Alt after the drag has started. The arrow keys never catch.

`--page` takes `half-letter` (the default), `a5`, `quarter-letter`, `a6`, or the size of one page such as `5x7in` or `120x170mm`.

## Tests

    make test       # spread geometry
    make test-gui   # drags the photo in the real window on a throwaway X display (Xvfb, xdotool, scrot)
