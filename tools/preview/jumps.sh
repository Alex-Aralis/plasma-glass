#!/bin/sh
# Looks for one-frame jumps as Liquid Glass popups come and go: something that changes all at once between two frames
# (a shade, a corner, an edge) where everything around those frames runs smoothly.
#   tools/preview/jumps.sh OUTDIR [SCENE...]    SCENE: launcher, docked, notifications, krunner, flicker, osd, click
#                                             (default: all)
# Each scene is recorded losslessly into OUTDIR/SCENE.mkv on the glass's own clock (KWIN_LIQUID_GLASS_CLOCK=step), which
# goes on by exactly 1/60 s from one frame to the next however long KWin takes to draw and capture one, so a slow or busy
# machine shows the same frames as a fast one and nothing in them is the recording's. jumps.py then prints each jump it
# finds, and this fails if there are any. The flicker scene is the exception: it runs in real time, and jumps.py looks for frames
# that the next one undoes. With the defaults of the glass's settings (GLASS="Shape/arrive=bubble ..."
# changes them, GLASSRC= takes yours) and Dark Frost (STYLE); KWIN_EFFECT as in common.sh.
set -eu
style=${STYLE:-repo-dark-frost}
. "$(dirname "$0")/common.sh"
OUTDIR=$(realpath -m "${1:?usage: jumps.sh OUTDIR [SCENE...]}"); shift
[ $# -gt 0 ] || set -- launcher docked notifications krunner flicker osd click
mkdir -p "$OUTDIR" "$WORK"
PYTHON=$(pil_python)
"$PYTHON" -c 'import numpy' 2>/dev/null || "$WORK/venv/bin/pip" install -q numpy
export STYLE="$style" GLASSRC="${GLASSRC-default}" WIDTH=1600 HEIGHT=1000 SCALE=1 REFRESH=120000 \
    KWIN_ENV="KWIN_LIQUID_GLASS_CLOCK=step ${KWIN_ENV:-}"
# shellcheck disable=SC2016  # (the session's shell fills in the applet's id)
toggle='qdbus6 org.kde.kglobalaccel /component/plasmashell org.kde.kglobalaccel.Component.invokeShortcut "activate widget $POPUP_ID"'
osd='qdbus6 org.kde.plasmashell /org/kde/osdService org.kde.osdService.volumeChanged'
notify='notify-send --app-name=plasma-glass --expire-time=60000'
failed=
for scene in "$@"; do
    printf '== %s\n' "$scene"
    rm -f "$OUTDIR/$scene.mkv"
    export STEPS="$OUTDIR/$scene.steps"
    case "$scene" in
        launcher|docked)  # opens, stays, closes, and opens again while it's still going back
            printf '%s\n' "0.1 $toggle" "1.8 $toggle" "2.0 $toggle" "3.6 $toggle" >"$STEPS"
            [ "$scene" = docked ] && dock=1 || dock=0
            DOCK=$dock POPUP=kickoff CROP=700 CROP_WIDTH=900 SECONDS_CAPTURED=4.6 sh "$HERE/panel.sh" "$OUTDIR/$scene.mp4" ;;
        notifications)  # three, one after the other
            printf '%s\n' "0.1 $notify --icon=mail-unread First 'It goes away again after the others have come.'" \
                "1.4 $notify --icon=document-edit Second 'It comes up beside the first.'" \
                "2.7 $notify --icon=dialog-information Third 'And this one above the second.'" >"$STEPS"
            STEPS_AREA='{"x": 1096, "y": 360, "width": 480, "height": 616}' SECONDS_CAPTURED=4.2 \
                sh "$HERE/popup.sh" "$OUTDIR/$scene.png" notify ;;
        krunner)  # closed with its results showing, and opened again
            printf '%s\n' "0.1 qdbus6 org.kde.krunner /App org.kde.krunner.App.toggleDisplay" \
                "1.2 qdbus6 org.kde.krunner /App org.kde.krunner.App.toggleDisplay" >"$STEPS"
            BUSY=0 PAD=200 SECONDS_CAPTURED=3 sh "$HERE/record.sh" "$OUTDIR/$scene.mp4" "system settings" ;;
        flicker)  # the same on a screen at scale 1.1, as it runs: its results unfold through all heights as it comes in
            BUSY=0 PAD=200 SECONDS_CAPTURED=5 TOGGLE_AT="0.5 1.7 3.0 4.0" WIDTH=1760 HEIGHT=1100 SCALE=1.1 REFRESH=60000 \
                STEPS='' KWIN_ENV='' sh "$HERE/record.sh" "$OUTDIR/$scene.mp4" "settings" ;;
        osd)  # louder, and louder again
            printf '%s\n' "0.1 $osd 40" "1.3 $osd 45" "1.5 $osd 50" >"$STEPS"
            CROP=1000 START=350 CROP_WIDTH=900 SECONDS_CAPTURED=2.6 SETTLE=0.3 sh "$HERE/panel.sh" "$OUTDIR/$scene.mp4" ;;
        click)  # on the panel
            # shellcheck disable=SC2016
            printf '%s\n' '0.1 printf "move 800 975\nwait 50\ndown\nwait 60\nup\nwait 60\n" | "$FAKEINPUT"' >"$STEPS"
            CLICKS="800 975" SECONDS_CAPTURED=3 sh "$HERE/panel.sh" "$OUTDIR/$scene.mp4" ;;
        *) echo "no scene $scene (see $0)" >&2; exit 2 ;;
    esac >"$OUTDIR/$scene.log" 2>&1 || { tail -5 "$OUTDIR/$scene.log" >&2; failed=1; continue; }
    # (KWin draws on without a shader that doesn't compile: smooth, but not what this is to look at)
    if grep -aE "Failed to load .*(shader|pass)" "$WORK/kwin.log" >&2; then failed=1; continue; fi
    [ -s "$OUTDIR/$scene.mkv" ] || { echo "nothing recorded, see $OUTDIR/$scene.log" >&2; failed=1; continue; }
    [ "$scene" = flicker ] && how=--flicker || how=$STEPS
    "$PYTHON" "$HERE/jumps.py" "$OUTDIR/$scene.mkv" "$how" || failed=1
done
[ -z "$failed" ]
