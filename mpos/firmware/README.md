# Firmware for the Z00L

These files are not part of the Linux kernel and not under its licence. Each keeps its own.

| File | What for | Where from |
| --- | --- | --- |
| `qcom/a300_pm4.fw`, `qcom/a300_pfp.fw` | Adreno 306 graphics | here, unchanged from [linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware); licence in `qcom/LICENSE.qcom` and `qcom/NOTICE.qcom` |
| `qcom/a420_pm4.fw`, `qcom/a420_pfp.fw` | Adreno 405 graphics (Snapdragon 615) | the same |
| `wlan/prima/WCNSS_qcom_wlan_nv.bin` | Wi-Fi and Bluetooth radio calibration | your phone: run `get-wifi-nv.sh` |
| `wcnss.*` | Wi-Fi and Bluetooth processor | your phone's modem partition, folder `image` |
| `mba.mbn`, `modem.*` | Modem and sound processor | your phone's modem partition, folder `image` |
| `venus.*` | Video encoder and decoder | your phone's modem partition, folder `image` |
| `regulatory.db`, `regulatory.db.p7s` | Wi-Fi rules by country | [wireless-regdb](https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git) |

The files marked "your phone" belong to ASUS and Qualcomm, who don't allow passing them on.
Every Z00L already has them.
