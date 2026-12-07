# MT6765-GKI-6.6-Kernel

Out-of-tree GKI 2.0 kernel modules for MediaTek MT6765 / MT6762 (Android 15 ACK / Linux 6.6).

联发科 MT6765 / MT6762 平台面向 Android 15 GKI 2.0（Linux 6.6）的外部内核驱动模块源码。

## Overview / 概述

- **Base kernel / 基础内核**: Google `android15-6.6` ACK (`6.6.143-android15-8`, commit `170954b20ad9`, build `16498190`, `gki_defconfig`)
- **Target SoC / 目标芯片**: MediaTek MT6765 / MT6762 (Cortex-A53, PowerVR GE8320, MT6357 PMIC/Codec, MT6631 Wi-Fi/BT)
- **Scope / 范围**: SoC-generic drivers only (40 `.ko` modules). Board-specific peripheral drivers (panels, touchscreens, sensors, chargers) are maintained separately in device repositories.
- **Reference device / 参考设备仓库**: [Chanyouhi/BF61-Linux6.6-Android17-ROM](https://github.com/Chanyouhi/BF61-Linux6.6-Android17-ROM)

## Directory Structure / 目录结构

```text
MT6765-GKI-6.6-Kernel/
├── gki_meta/
│   ├── gki-info.txt                  # Upstream ACK release/build metadata
│   ├── gki_defconfig                 # Upstream gki_defconfig
│   ├── ack_gcc_out.config            # Kernel .config used for 6.6.143-android15-8
│   ├── Module.symvers                # GKI kernel symbol table
│   └── ack_gcc_s2_combined.symvers   # Combined GKI + Stage-1 symbol table
├── modules/
│   ├── stage1/   (11 modules)        # Core boot drivers
│   ├── stage2/   (25 modules)        # Display, GPU, USB, audio, connectivity, SoC drivers
│   ├── spm/      (1 module)          # SPM/PSCI deep suspend driver
│   └── extra/    (3 modules)         # sysirq, efuse, pwm_bl
└── configs/
    ├── soc_modules_stage1.list
    └── soc_modules_stage2.list
```

## Module List (40 Modules) / 模块清单

### Core Boot (`modules/stage1/` + `modules/extra/`, 14 modules)
- Clocks & pinctrl: `clk-mtk-bf61`, `pinctrl-mt6765-bf61`, `irq-mtk-sysirq`, `nvmem-mtk-efuse`
- PMIC & power domains: `mtk-pm-domains`, `mtk-pmic-wrap`, `mt6397-core`, `mt6357-regulator`, `rtc-mt6397`, `mtk-pmic-keys`
- Storage, UART, watchdog, backlight: `mtk-sd`, `8250_mtk`, `mtk_wdt` (reboot notifier sets `WDT_NONRST_REG2 = 3` for `adb reboot bootloader`), `pwm_bl`

### SoC Subsystems (`modules/stage2/` + `modules/spm/`, 26 modules)
- Display & media: `mtk-smi`, `mtk_iommu`, `mtk-cmdq-mailbox`, `mtk-mmsys`, `mtk-mutex`, `mediatek-drm`, `pwm-mtk-disp`, `phy-mtk-mipi-dsi-drv`
- GPU: `pvrsrvkm` (PowerVR Rogue GE8320)
- USB: `phy-mtk-tphy`, `musb_hdrc`, `mediatek_musb`
- Audio: `snd-soc-mt6357` (includes PMIC ACCDET EINT0 3.5mm jack detection), `snd-soc-mt6765-afe`, `snd-soc-mt6765-mt6357`
- Connectivity (MT6631): `cfg80211`, `wmt_drv`, `connadp`, `wlan_drv_gen4m`, `wmt_chrdev_wifi`, `bt_drv_connac1x`
- SoC misc & suspend: `i2c-mt65xx`, `mt6577_auxadc`, `mtk_thermal`, `mt6765-cpufreq`, `mt6765_spm_gki`

## Build Instructions / 编译步骤

The base kernel uses upstream Google `android15-6.6` ACK without in-tree MTK drivers and is not mirrored in this repository.

### 1. Fetch and build the base ACK kernel
```bash
git clone --depth=1 https://android.googlesource.com/kernel/common -b android15-6.6 ack_common
cd ack_common
git fetch --depth=1 origin 170954b20ad9307c64c3ce705b609f50852e65ad
git checkout 170954b20ad9307c64c3ce705b609f50852e65ad

mkdir -p out
cp /path/to/MT6765-GKI-6.6-Kernel/gki_meta/ack_gcc_out.config out/.config
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz modules_prepare
```

### 2. Build out-of-tree MT6765 modules
```bash
KDIR=/path/to/ack_common/out
CROSS=aarch64-linux-gnu-

make -C "$KDIR" M="$PWD/modules/stage1" ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/extra"  ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules

cat "$KDIR/Module.symvers" modules/stage1/Module.symvers modules/extra/Module.symvers > /tmp/s2.symvers

make -C "$KDIR" M="$PWD/modules/stage2"          KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/phy_dsi"  KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/cfg80211" KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/conn"     KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/spm"             KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
```

## License

GPL-2.0. See [`LICENSE`](LICENSE).
