# MPOS kernel for the ASUS ZenFone 2 Laser (Z00L)

Linux 7.4.0-rc1 for the ASUS ZenFone 2 Laser ZE550KL (codename Z00L, Qualcomm
Snapdragon 410 / MSM8916). It is the kernel of MPOS, a custom ROM based on
LineageOS 24, and has been tested on a real device.

It is based on [msm8916-mainline](https://github.com/msm8916-mainline/linux),
branch `wip/msm8916/7.4-rc1`, with the hardware support and fixes the Z00L needs
on top.

> **Status: in development.** This is a release candidate of Linux with work
> still going on, meant for testing and development, not for everyday use.

## What works

| Part | State |
| --- | --- |
| Display (both 720p panel types) and touchscreen | Driver included, in use on one of the two panels |
| Graphics (Adreno 306, freedreno) | Working |
| Wi-Fi | Working |
| Sound | Working |
| Rear camera (Toshiba T4K37), autofocus, flash, laser distance sensor | Working |
| Front camera (OV5670) | Working, colours still being tuned |
| Hardware video encoder (Venus) | Working |
| Hardware video decoder (Venus) | Not used yet |
| Battery, charging, temperature control | Working |
| Notification LED | Working |
| USB to a computer (adb) | Working |
| USB OTG, USB audio | Not yet |
| exFAT and NTFS | Turned off |

## What was changed

- **Display and graphics:** the CPT 5.5" OTM1284A panel, and fixes for the MSM
  display, DSI and Adreno 306 drivers, including the GPU's memory clock.
- **Cameras:** a new driver for the Toshiba T4K37 sensor and the SKY81296 flash
  LEDs, and changes to CAMSS and the VL6180 laser sensor.
- **Video:** fixes for the Venus firmware loading, buffers and encoder.
- **Sound, Wi-Fi and Bluetooth:** fixes for the codec, QDSP6 and WCNSS drivers.
- **Power:** battery readings, a temperature sensor interrupt storm, and USB
  while the phone sleeps.

`git log` separates the imported base from the Z00L changes.

## Building

You need clang/LLVM, bindgen, and Rust 1.92 with its sources:

```sh
rustup toolchain install 1.92.0 --profile minimal --component rust-src
mpos/build.sh
```

The result is `../kernel-out/Image.gz-dtb`: the kernel with the Z00L device tree
appended. Set `KOUT` for another output folder and `JOBS` for the number of
parallel jobs.

Firmware files belong to their owners and are not included. To build the GPU
microcode into the kernel, set `FIRMWARE_DIR` to a folder that holds
`qcom/a300_pm4.fw` and `qcom/a300_pfp.fw`.

## Starting it

The kernel is started by [lk2nd](https://github.com/msm8916-mainline/lk2nd) from
an Android boot image made with your ROM's ramdisk:

```sh
fastboot boot boot.img
```

This starts it once, without installing anything. Unlocking and flashing a phone
can erase or damage it: back up first. You do this at your own risk.

## Licence

The Linux kernel is licensed under the GNU General Public License version 2
only, with the Linux syscall exception. See [LICENSE](LICENSE), [COPYING](COPYING)
and the `LICENSES` folder. Individual files name their own licence and authors.

## Credits

- The Linux kernel developers
- The [msm8916-mainline](https://github.com/msm8916-mainline) project
- ASUS, for the published kernel source of the ZenFone 2 Laser
- The Android Open Source Project, for `mpos/android-base.config`
