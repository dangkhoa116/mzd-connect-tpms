#!/bin/sh
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
# SPDX-License-Identifier: LicenseRef-Proprietary
# Read-only corruption check, NOT authentication. No sha256sum -c or eval.
# Optional first argument is the kit root; stdout is the complete report.
ROOT=${1:-$(dirname "$0")}
cd "$ROOT" || exit 1
OK=0; CHANGED=0; MISSING=0; UNLISTED=0; INVALID=0
LISTED='
'
# Keep in step with FILES/SWFILES in tpms-install.sh (tested in Python).
# This list must never come from the manifest being checked. TPMS's own
# files only: the launcher (install-patches.sh) and TouchTune's files may be
# another kit's on a shared stick, so they are neither required nor listed.
MANIFEST=TPMS-SHA256SUMS.txt
REQUIRED="tpms-kit-check.sh tpms-install.sh tpms-touch.sh tpms-rollback.sh tpms-precheck.sh tpms-v3.sh TPMS-BUILD-INFO.txt
tpms-kit/tpms-boot.sh tpms-kit/tpms-loader.js tpms-kit/tpmsd.lua tpms-kit/tpms-cmd.lua
tpms-kit/hmi/tpms.js tpms-kit/hmi/tpms.css tpms-kit/hmi/car.png tpms-kit/hmi/stage.png
tpms-kit/hmi/glow.png tpms-kit/hmi/glow-bad.png tpms-kit/hmi/scan.png tpms-kit/hmi/gear.png
tpms-kit/hmi/carx_top.png tpms-kit/hmi/carx_front.png
tpms-kit/hmi/IcnTpmsLang_En.png tpms-kit/hmi/IcnTpmsLang_Ds.png
tpms-kit/hmi/IcnTpmsSwap_En.png tpms-kit/hmi/IcnTpmsSwap_Ds.png
tpms-kit/tpms-bds-wrapper.sh tpms-kit/libtpms-v3.so tpms-kit/ble.bts"
if [ ! -f "$MANIFEST" ]; then
    echo "MISSING $MANIFEST - Bo cai khong co danh sach kiem tra / kit has no checksum list"
    MISSING=1
elif ! command -v sha256sum >/dev/null 2>&1 && ! command -v openssl >/dev/null 2>&1; then
    echo 'ERROR SHA-256 unavailable (need sha256sum or openssl)'
    INVALID=1
else
    while IFS= read -r line || [ -n "$line" ]; do
        hash=${line%% *}
        rest=${line#"$hash"}
        case "$rest" in
            '  '*) file=${rest#'  '} ;;
            ' *'*) file=${rest#' *'} ;;
            *) echo "INVALID $MANIFEST - expected hash and relative path"; INVALID=$((INVALID + 1)); continue ;;
        esac
        case "$hash" in
            *[!0-9a-f]*|'') hash=invalid ;;
        esac
        case "$file" in
            ''|/*|../*|*/../*|*/..|./*|*/./*|*/.|*.up|*\\*)
                echo "INVALID $MANIFEST - unsafe or unsupported path"; INVALID=$((INVALID + 1)); continue ;;
        esac
        if [ "${#hash}" != 64 ]; then
            echo "INVALID $MANIFEST - bad hash for $file"
            INVALID=$((INVALID + 1)); continue
        fi
        case "$LISTED" in
            *"
$file
"*) echo "INVALID $MANIFEST - duplicate $file"; INVALID=$((INVALID + 1)); continue ;;
        esac
        LISTED="$LISTED$file
"
        if [ ! -f "$file" ]; then
            echo "MISSING $file"; MISSING=$((MISSING + 1))
        else
            # stdin avoids sha256sum's escaped filename format, including spaces.
            if command -v sha256sum >/dev/null 2>&1; then
                actual=$(sha256sum < "$file" 2>/dev/null) || actual=error
                actual=${actual%% *}
            else
                # The extracted 74.00.331 BB lacks SHA applets. Its own
                # OpenSSL 1.0.1u provides the same SHA-256 digest (no signing).
                actual=$(openssl dgst -sha256 < "$file" 2>/dev/null) || actual=error
                actual=${actual##* }
            fi
            if [ "$actual" = "$hash" ]; then
                OK=$((OK + 1))
            else
                echo "CHANGED $file"; CHANGED=$((CHANGED + 1))
            fi
        fi
    done < "$MANIFEST"
fi
for file in $REQUIRED; do
    case "$LISTED" in
        *"
$file
"*) ;;
        *) echo "UNLISTED $file"; UNLISTED=$((UNLISTED + 1)) ;;
    esac
done
echo "kit: $OK ok, $CHANGED changed, $MISSING missing, $UNLISTED unlisted, $INVALID invalid"
[ "$CHANGED" = 0 ] && [ "$MISSING" = 0 ] && [ "$UNLISTED" = 0 ] && [ "$INVALID" = 0 ]
