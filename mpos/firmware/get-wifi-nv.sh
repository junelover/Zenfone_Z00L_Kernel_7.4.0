#!/usr/bin/env bash
# Takes the Wi-Fi/Bluetooth calibration of the ZE550KL from your own phone and makes it fit
# this kernel. The phone runs a ROM with ASUS's vendor files, with USB debugging on:
#   mpos/firmware/get-wifi-nv.sh [a file you already copied]
# Result: wlan/prima/WCNSS_qcom_wlan_nv.bin beside this script; it belongs in /vendor/firmware.
#
# ASUS's file starts with 4 bytes that its own driver skips. Mainline sends the file as it is;
# with those bytes the radio neither sends nor receives.
set -euo pipefail
HERE=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
OUT=$HERE/wlan/prima/WCNSS_qcom_wlan_nv.bin
TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT
if (( $# )); then
    cat "$1" > "$TMP"
else
    adb pull /system/vendor/firmware/wlan/prima/WCNSS_qcom_wlan_nv_ze550kl.bin "$TMP" >/dev/null
fi
size=$(stat -c %s "$TMP")
[[ $size == 31723 ]] || { echo "unexpected size $size (31723 expected): not ASUS's ZE550KL file" >&2; exit 1; }
mkdir -p "$(dirname "$OUT")"
tail -c +5 "$TMP" > "$OUT"
echo "written: $OUT"
