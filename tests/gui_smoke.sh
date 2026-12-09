#!/bin/sh
# Opens the real window on a private X display, drags the photo with the
# mouse and checks the screen. The display and the app are both torn down
# when the run ends, and the whole thing is cut off after a minute and a half.
set -e
cd "$(dirname "$0")/.."
exec xvfb-run -a -s "-screen 0 1280x900x24 -nolisten tcp" \
    timeout 90 python3 tests/gui_smoke.py
