#!/bin/sh
# Screenshot of System Settings opened on a page, as KRunner's System Settings results open it.
#   tools/preview/settings.sh OUT.png KCM ["ARGS"]      e.g. kcm_keys "kwin Maximize Window"
# ARGS2="..." then sends other arguments to the open page (OUT-before.png is just before).
# INPUT=file: fakeinput commands (fakeinput.c) sent to the open page before the shot, e.g. to open a menu or a dialog;
# WINDOW=maximized|left: the window's state. With STEPS (see frames.py step) and SECONDS_CAPTURED it's recorded into
# OUT's name with .mkv instead, on the glass's own clock (KWIN_ENV=KWIN_LIQUID_GLASS_CLOCK=step).
# APP=dolphin: another program instead, with KCM as its argument (a folder, say); GLASS="Windows/glass=dolphin" has it glass.
# SYSTEMSETTINGS_ENV="QT_PLUGIN_PATH=$(tools/patch-dev.sh kcm-keys)" loads a dev build of the Shortcuts page.
set -eu
. "$(dirname "$0")/common.sh"
OUT=$(realpath -m "${1:?usage: settings.sh OUT.png KCM [ARGS]}"); KCM="${2:?usage: settings.sh OUT.png KCM [ARGS]}"
export ARGS2="${ARGS2:-}" SYSTEMSETTINGS_ENV="${SYSTEMSETTINGS_ENV:-}"
export WINDOW="${WINDOW:-}" APP="${APP:-}"
if [ -n "${INPUT:-}" ] || [ -n "${STEPS:-}" ]; then FAKEINPUT=$(fakeinput); export FAKEINPUT; fi
if [ -n "${INPUT:-}" ]; then HOVER_INPUT=$(realpath "$INPUT"); export HOVER_INPUT; fi
if [ -n "${STEPS:-}" ]; then mkdir -p "$WORK"; TOOL_PYTHON=$(pil_python); export TOOL_PYTHON; rm -f "$WORK/record.mkv"; fi
prepare
rm -f "$WORK/state/systemsettingsstaterc"  # or it opens maximized after a WINDOW=maximized
run_session settings "$KCM" "${3:-}"
if [ -n "${STEPS:-}" ]; then
    [ -s "$WORK/record.mkv" ] || die "nothing recorded (see $WORK/*.log)"
    mv "$WORK/record.mkv" "${OUT%.*}.mkv"; echo "${OUT%.*}.mkv"; exit
fi
crop_to_changes "$OUT" ${ARGS2:+"$WORK/shots/before.png" "${OUT%.png}-before.png"}
