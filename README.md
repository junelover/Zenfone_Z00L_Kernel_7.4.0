# MPOS kernel for the ASUS ZenFone 2 Laser (Z00L)

Linux 7.4 for both versions of the ASUS ZenFone 2 Laser ZE550KL (codename Z00L,
label Z00LD): the one with the Qualcomm Snapdragon 410 (MSM8916) and the one with
the Snapdragon 615 (MSM8939). It is the kernel of MPOS, a custom ROM based on
LineageOS 24, and has been tested on one real phone of each version.

It is based on [msm8916-mainline](https://github.com/msm8916-mainline/linux),
branch `wip/msm8916/7.4-rc1`, moved to the final Linux 7.4 release, with the
hardware support and fixes the Z00L needs on top.

> **Status: in development.** Work is still going on. It is meant for testing and
> development, not for everyday use yet.

## Which version do you have?

The label, the recovery and fastboot call both versions the same. The chip tells
them apart:

```sh
adb shell cat /sys/devices/soc0/soc_id     # 206: MSM8916, 239: MSM8939
```

The MSM8939 also has eight processor cores instead of four. Each version needs its
own device tree, see [Building](#building).

## Hardware: Snapdragon 410 (MSM8916)

Tested on a ZE550KL with 2 GB of memory.

### Supported

| Part | State |
| --- | --- |
| Processor, frequency scaling, deep sleep | Working |
| Display (720p, two panel types) | Working on the CPT 5.5" OTM1284A panel; the driver for the other type is included, untested |
| Touchscreen (FocalTech FT5x06), keys below the screen, double tap to wake | Working |
| Graphics (Adreno 306, freedreno) | Working |
| Internal storage and microSD card | Working |
| Wi-Fi 2.4 GHz (WCN3620) | Working |
| Bluetooth: music, headset microphone | Working |
| FM radio (WCNSS) | Working, with wired headphones as the aerial; needs a radio service in the ROM |
| GPS | Working over QMI, needs a GNSS service in the ROM. Weak reception on the test phone, with an ASUS-based 3.10 kernel too |
| Mobile data (LTE) | Working over QMI, with a SIM in either slot; needs a data service in the ROM. LTE on one slot at a time |
| Loudspeaker, earpiece, microphone | Working |
| Headphone jack, headset microphone and buttons | Working |
| Rear camera (Toshiba T4K37) with autofocus (DW9714) | Working |
| Flash (SKY81296) and laser distance sensor (VL6180X) | Working |
| Front camera (OmniVision OV5670) | Working |
| Hardware video encoder (Venus, H.264) | Working |
| Hardware video decoder (Venus: H.264, VP8, MPEG-4, Xvid, H.263, MPEG-2, VC-1, WMV3) | Working |
| Motion sensor and gyroscope (MPU6515), compass (AK09911) | Working |
| Light and proximity sensor (CM36686 / VCNL4040) | Working |
| Vibration, notification LED, volume and power keys | Working |
| Battery level, charging (SMB358), temperature control | Working |
| USB to a computer (adb, file transfer) | Working |
| USB OTG storage: FAT32, exFAT, NTFS | Working |
| USB sound cards and headsets | Driver included, not fully tested |

### Not supported

| Part | State |
| --- | --- |
| Phone calls | No sound path for calls between modem and codec |
| SMS | Untested, MPOS has no service for it |
| Second microphone (noise cancelling) | Gave no signal on the test phone, cause unknown |
| HEVC and VP9 in hardware | Not used, played in software |

## Hardware: Snapdragon 615 (MSM8939)

Tested on a ZE550KL with 3 GB of memory and the 720p panel. This version is newer
and less tested than the other one.

### Supported

| Part | State |
| --- | --- |
| Processor: all eight cores, up to 1.5 GHz (fast four) and 1.1 GHz (economical four) | Working. The voltages in the device tree are for chips of speed bin 2, like the one tested |
| Processor idle states (single cores switched off), suspend and wake-up | Working |
| Display (720p, OTM1284A panel), brightness, touchscreen | Working |
| Graphics (Adreno 405, freedreno) | Working |
| Internal storage | Working |
| Bluetooth: music | Working |
| Mobile data (LTE) | Working over QMI with a SIM in slot 2, needs a data service in the ROM |
| Loudspeaker, main microphone | Working |
| Hardware video encoder (Venus, H.264) | Working |
| Hardware video decoder (Venus: H.264, HEVC, VP8, MPEG-4, Xvid, H.263, MPEG-2) | Working |
| Battery level, charging (SMB358), temperature control | Working |
| USB to a computer (adb) | Working |

### With limits

| Part | State |
| --- | --- |
| Wi-Fi 2.4 GHz (WCN3620) | Full speed right beside an access point, poor a few metres away on the test phone. ASUS's own kernel and driver did as badly there, so that phone's radio or antenna is the likely cause |
| SIM slot 1 | The SIM gave no answer there on the test phone, cause unknown |
| microSD card | Switched off in the device tree (`&sdhc_2`), not tested |
| Memory bus | Always at its highest speed, which costs battery |

### Not tested yet

| Part | State |
| --- | --- |
| Rear and front camera, flash, laser distance sensor | The drivers find the parts, no picture taken yet |
| Light and proximity sensor, motion sensor, compass | The drivers find the parts |
| Earpiece, second microphone, headphone jack | Not checked by ear |
| GPS, FM radio, VC-1 and WMV3 in hardware, USB OTG | Not tried |

Phone calls have no sound path, as on the other version.

## What was changed

- **Display and graphics:** the CPT 5.5" OTM1284A panel, and fixes for the MSM
  display, DSI and Adreno 306 drivers, including the GPU's memory clock.
- **Touch:** the keys below the screen wait for a short press, so a swipe up from
  the bottom edge is a swipe and no key press.
- **Cameras:** a new driver for the Toshiba T4K37 sensor and the SKY81296 flash
  LEDs, changes to CAMSS and the VL6180 laser sensor, and an end to the camera
  interrupt storm (about 200,000 a second).
- **Video:** fixes for the Venus firmware loading, buffers, encoder and decoder,
  and VC-1 and WMV3 decoding: a picture buffer for the firmware to start with, and
  the RCV header marked as codec settings.
- **Sound, Wi-Fi and Bluetooth:** fixes for the codec, QDSP6 and WCNSS drivers, and
  the SCO audio link for Bluetooth headsets. Headphones and headsets are told
  apart reliably, without phantom button presses.
- **FM radio:** the sound path from the WCNSS to the QDSP6, and its control channel.
- **Sensors:** the motion sensor's axes match the way it is mounted.
- **Power:** battery readings, charging limits by battery temperature, ASUS's
  end-of-charge current, a temperature sensor interrupt storm, and USB while the
  phone sleeps.
- **Snapdragon 615:** a device tree for the 720p phone, a driver for the NCP6335D
  voltage chip of the processors (with the memory rail, cache timing and cluster
  interconnect that have to follow it), more processor speeds, switched-off idle
  cores, the camera clock, and the two clusters when the boot loader drops the
  `cpu-map`.
- **Microphones (both versions):** both supplies share one setting for their
  capacitor, and the second overwrote the first. The supply then oscillated near
  19 kHz and covered the sound on the Snapdragon 615 phone.
- **Video start (both versions):** a first start without firmware left Venus clocks
  on and its cores in a state the next start could not leave.
- **Safety:** the phone restarts by itself 10 seconds after a kernel crash or a
  lock-up.

`git log` separates the first imported base from the Z00L changes. The move to
Linux 7.4 is a commit of its own on top.

## Building

You need clang/LLVM, bindgen, and Rust 1.92 with its sources:

```sh
rustup toolchain install 1.92.0 --profile minimal --component rust-src
mpos/build.sh
```

The results are in `../kernel-out`, each the kernel with one device tree appended:

| File | For |
| --- | --- |
| `Image.gz-dtb` | Snapdragon 410 (MSM8916) |
| `Image.gz-dtb-msm8939` | Snapdragon 615 (MSM8939) |

Don't start one version with the other's file: voltages and clocks differ. Set `KOUT` for another output folder and `JOBS` for the number of
parallel jobs.

The Adreno 306 firmware in [mpos/firmware](mpos/firmware/README.md) is built in, the
Adreno 405's belongs in your ROM's firmware folder. The
Wi-Fi, Bluetooth, modem and video firmware belongs to ASUS and Qualcomm and is not
included: every Z00L already has it, and that page says where. The script
`mpos/firmware/get-wifi-nv.sh` takes the Wi-Fi calibration from your phone.

## Starting it

The kernel is started by [lk2nd](https://github.com/msm8916-mainline/lk2nd) from
an Android boot image made with your ROM's ramdisk:

```sh
fastboot boot boot.img
```

The Snapdragon 615 version relies on lk2nd to start its other cores. lk2nd takes the
720p phone for the ZE551KL ("1080p"); the device tree names the right panel itself.

`fastboot boot` starts it once, without installing anything. Unlocking and flashing a phone
can erase or damage it: back up first. You do this at your own risk.

## Licence

The Linux kernel is licensed under the GNU General Public License version 2
only, with the Linux syscall exception. See [LICENSE](LICENSE), [COPYING](COPYING)
and the `LICENSES` folder. Individual files name their own licence and authors.

The files in `mpos/firmware/qcom` are not under the GPL: see
[LICENSE.qcom](mpos/firmware/qcom/LICENSE.qcom).

## Credits

- The Linux kernel developers
- The [msm8916-mainline](https://github.com/msm8916-mainline) project
- The linux-firmware project, for the graphics firmware
- ASUS, for the published kernel source of the ZenFone 2 Laser
- The Android Open Source Project, for `mpos/android-base.config`
