#!/bin/sh
# install-patches.sh - the touch launcher for this stick.
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
#
# TouchTune's update trigger (github.com/Miatafy/TouchTune, GPL-3.0, by
# Miatafy) runs a file of this name from the stick root, as root, when
# INSTALL is tapped on Mazda's update dialog. One stick can carry two touch
# kits, so this only chooses:
#
#   wcp-touch.sh present (the wireless-CarPlay kit's own install-patches.sh,
#   renamed and otherwise untouched):  TPMS / CARPLAY / HUY
#   otherwise:                         straight to tpms-touch.sh
#
# Both payloads check for themselves that the car is up and do nothing if
# it is not. BusyBox ash.

HERE=$(cd "$(dirname "$0")" 2>/dev/null && pwd) || HERE=$(dirname "$0")
DIALOG=/jci/tools/jci-dialog

if [ -f "$HERE/wcp-touch.sh" ] && [ -x "$DIALOG" ]; then
    killall -q jci-dialog 2>/dev/null || true
    "$DIALOG" --3-button-dialog --title="TPMS / CarPlay" \
        --text="Chon / Choose:\n\nTPMS = ap suat lop / tyre pressure\nCARPLAY = CarPlay khong day / wireless CarPlay\nHUY = Cancel" \
        --ok-label="TPMS" --cancel-label="CARPLAY" --button3-label="HUY" \
        > /dev/null 2>&1
    case "$?" in
        0) exec sh "$HERE/tpms-touch.sh" ;;
        1) exec sh "$HERE/wcp-touch.sh" ;;
        *) exit 0 ;;
    esac
fi
exec sh "$HERE/tpms-touch.sh"
