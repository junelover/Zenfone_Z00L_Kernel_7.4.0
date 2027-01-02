#!/usr/bin/env bash
# Builds the MPOS kernel for the ASUS ZenFone 2 Laser (Z00L, ZE550KL).
#   mpos/build.sh [make targets]      (default: Image.gz, both Z00L device trees and the modules)
# Output: $KOUT (default ../kernel-out). lk2nd boots Image.gz-dtb (Snapdragon 410) or
# Image.gz-dtb-msm8939 (Snapdragon 615).
#
# Needs clang/LLVM, bindgen, and Rust with its sources:
#   rustup toolchain install 1.92.0 --profile minimal --component rust-src
# FIRMWARE_DIR: a folder with qcom/a300_pm4.fw and qcom/a300_pfp.fw to build in
# (default mpos/firmware; set it to nothing to leave them out).
# Set PATH, RUSTC, RUSTFMT and BINDGEN when they are not the default ones.
set -euo pipefail
SRC=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
KOUT=${KOUT:-$SRC/../kernel-out}
FIRMWARE_DIR=${FIRMWARE_DIR-$SRC/mpos/firmware}
mkdir -p "$KOUT"
KOUT=$(cd "$KOUT" && pwd)
MK=(make -C "$SRC" O="$KOUT" ARCH=arm64 LLVM=1
    RUSTC="${RUSTC:-rustc}" RUSTFMT="${RUSTFMT:-rustfmt}" BINDGEN="${BINDGEN:-bindgen}"
    -j"${JOBS:-$(nproc)}")

"${MK[@]}" -s msm8916_defconfig
"$SRC/scripts/kconfig/merge_config.sh" -m -O "$KOUT" "$KOUT/.config" \
    "$SRC/mpos/android-base.config" "$SRC/mpos/mpos.config" >/dev/null
if [[ -n ${FIRMWARE_DIR:-} ]]; then
    printf '%s\n' 'CONFIG_EXTRA_FIRMWARE="qcom/a300_pm4.fw qcom/a300_pfp.fw"' \
        "CONFIG_EXTRA_FIRMWARE_DIR=\"$FIRMWARE_DIR\"" >> "$KOUT/.config"
fi
"${MK[@]}" -s olddefconfig

# Fail early if a required option did not survive dependency resolution.
missing=0
for opt in RUST ANDROID_BINDER_IPC_RUST DRM_MSM DRM_PANEL_ASUS_Z00L_OTM1284A \
           DRM_PANEL_ASUS_Z00L_CPT5P5_OTM1284A BLK_DEV_DM DM_VERITY IP_NF_FILTER CPUSETS_V1 \
           MEMCG_V1 EROFS_FS DMABUF_HEAPS_SYSTEM USERFAULTFD ZRAM TOUCHSCREEN_EDT_FT5X06 \
           USB_CONFIGFS_F_FS PSI TRACING EVENT_TRACING CGROUP_BPF FUSE_FS CHARGER_SMB347 \
           BATTERY_PM8916_BMS_VM REGULATOR_NCP6335D ARM_QCOM_SPM_CPUIDLE; do
    grep -q "^CONFIG_$opt=y" "$KOUT/.config" || { echo "missing: CONFIG_$opt" >&2; missing=1; }
done
(( missing == 0 )) || exit 1
[[ ${1:-} == config ]] && exit 0

if (( $# )); then "${MK[@]}" "$@"; else "${MK[@]}" Image.gz qcom/msm8916-asus-z00l.dtb qcom/msm8939-asus-z00l.dtb modules; fi
B=$KOUT/arch/arm64/boot
for v in "msm8916 Image.gz-dtb" "msm8939 Image.gz-dtb-msm8939"; do
    read -r soc out <<< "$v"
    dtb=$B/dts/qcom/$soc-asus-z00l.dtb
    if [[ -f $B/Image.gz && -f $dtb ]]; then
        cat "$B/Image.gz" "$dtb" > "$KOUT/$out"
        echo "built: $KOUT/$out"
    fi
done
