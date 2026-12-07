# MT6765 / MT6762 Pure GKI 2.0 Kernel Platform (Android 15 · Linux 6.6)

> **Pure GKI 2.0 modular out-of-tree kernel driver platform for MediaTek MT6765 / MT6762 (Helio P35 / P22 / G25 / G35 / A22) SoCs**, targeting official Google **`android15-6.6`** ACK (`6.6.143-android15-8`) with **zero SoC drivers built into `vmlinux`**.
>
> **联发科 MT6765 / MT6762 平台纯 GKI 2.0 模块化内核驱动底座**，基于 Google 官方 **`android15-6.6`** ACK（`6.6.143-android15-8`、`gki_defconfig`），实现 **内核本体 0 侵入、40 个 SoC 平台通用驱动 100% 外部 `.ko` 模块化**。

---

## Architecture Highlights / 架构核心亮点

| Item / 项目 | Details / 说明 |
|---|---|
| **Base Kernel / 基础内核** | Official Google `android15-6.6` ACK (`gki_defconfig`, commit `170954b20ad9`, build `16498190`) — **0 MediaTek built-in drivers** |
| **Architecture / 架构形态** | **Pure GKI 2.0** (Boot Header v3 + `vendor_boot` Stage-1 + `/vendor/lib/modules` Stage-2) |
| **Target SoC / 目标芯片** | MediaTek **MT6765 / MT6762** (8× Cortex-A53 ARMv8.0, PowerVR Rogue GE8320, MT6357 PMIC/Codec, MT6631 Wi-Fi/BT) |
| **Scope / 仓库边界** | **SoC-generic drivers ONLY (40 `.ko` modules)**. Board-specific peripherals (panels, touch, sensors, chargers) are strictly decoupled into device repositories |
| **Reference Device / 参考机型实现** | [**Chanyouhi/BF61-Linux6.6-Android17-ROM**](https://github.com/Chanyouhi/BF61-Linux6.6-Android17-ROM) (Famue BF61 running Android 17 `SELinux Enforcing`, 4 boot modes verified) |

---

## Repository Layout / 仓库目录结构

```text
MT6765-GKI-6.6-Kernel/
├── gki_meta/                         # Official android15-6.6 ACK baseline contract (zero-intrusion proof)
│   ├── gki-info.txt                  # Upstream KERNEL_RELEASE & build ID (16498190 / 170954b20ad9)
│   ├── gki_defconfig                 # Upstream Google gki_defconfig
│   ├── ack_gcc_out.config            # Exact .config used to build 6.6.143-android15-8
│   ├── Module.symvers                # GKI kernel KMI symbol table
│   └── ack_gcc_s2_combined.symvers   # Combined GKI + Stage-1 symbol table for Stage-2 builds
├── modules/
│   ├── stage1/   (11 modules)        # Core boot drivers: clocks, pinctrl/EINT, PMIC MT6357, eMMC, UART, WDT
│   ├── stage2/   (25 modules)        # SoC subsystems: DRM, CMDQ, IOMMU/SMI, MUSB, ASoC Audio, PowerVR GPU, MT6631 Wi-Fi/BT
│   ├── spm/      (1 module)          # MT6765 S6 hardware deep-suspend driver (mt6765_spm_gki)
│   └── extra/    (3 modules)         # irq-mtk-sysirq, nvmem-mtk-efuse, pwm_bl
└── configs/
    ├── soc_modules_stage1.list       # Verified Stage-1 SoC module load order
    └── soc_modules_stage2.list       # Verified Stage-2 SoC module list
```

---

## Complete SoC Module Inventory (40 Modules) / 40 个 SoC 平台通用模块清单

### 1. Core Boot & Power (`modules/stage1/` + `modules/extra/`, 14 modules)
- **Clocks & Pin Control**: `clk-mtk-bf61.ko` (MT6765 clock tree + FHCTL/PLL), `pinctrl-mt6765-bf61.ko` (MT6765 pinctrl + EINT), `irq-mtk-sysirq.ko`, `nvmem-mtk-efuse.ko`
- **PMIC & Power Domains**: `mtk-pm-domains.ko`, `mtk-pmic-wrap.ko`, `mt6397-core.ko`, `mt6357-regulator.ko`, `rtc-mt6397.ko`, `mtk-pmic-keys.ko`
- **Storage, Serial & Reset**: `mtk-sd.ko` (eMMC/SD), `8250_mtk.ko` (UART), `mtk_wdt.ko` (**includes `devm_register_reboot_notifier` writing `WDT_NONRST_REG2 = 3` so `adb reboot bootloader` enters stock LK fastboot cleanly with auto-clear!**), `pwm_bl.ko`

### 2. SoC Subsystems, GPU, Display, Audio & Connectivity (`modules/stage2/` + `modules/spm/`, 26 modules)
- **Display & Media Pipeline**: `mtk-smi.ko`, `mtk_iommu.ko`, `mtk-cmdq-mailbox.ko`, `mtk-mmsys.ko`, `mtk-mutex.ko`, `mediatek-drm.ko`, `pwm-mtk-disp.ko`, `phy-mtk-mipi-dsi-drv.ko`
- **GPU**: `pvrsrvkm.ko` (Imagination **PowerVR Rogue GE8320** DDK ported to Linux 6.6 GKI)
- **USB**: `phy-mtk-tphy.ko`, `musb_hdrc.ko`, `mediatek_musb.ko` (MUSB dual-role OTG + ADB/FastbootD FunctionFS)
- **Audio**: `snd-soc-mt6357.ko` (includes **PMIC ACCDET EINT0 3.5mm headphone jack detection**), `snd-soc-mt6765-afe.ko`, `snd-soc-mt6765-mt6357.ko`
- **Connectivity (MT6631)**: `cfg80211.ko`, `wmt_drv.ko`, `connadp.ko`, `wlan_drv_gen4m.ko`, `wmt_chrdev_wifi.ko`, `bt_drv_connac1x.ko`
- **SoC Misc & Deep Sleep**: `i2c-mt65xx.ko`, `mt6577_auxadc.ko`, `mtk_thermal.ko`, `mt6765-cpufreq.ko`, `mt6765_spm_gki.ko` (true **S6 hardware deep suspend** via SPM + PSCI)

---

## Building Against Upstream Google `android15-6.6` ACK / 编译指南

Because the base kernel itself is **100% untouched Google `android15-6.6` ACK**, we intentionally do **not** mirror the ~1 GB upstream kernel tree here.

### Step 1: Fetch & Build the Base Pure GKI Kernel
```bash
# Fetch upstream Google android15-6.6 ACK at the exact verified commit
git clone --depth=1 https://android.googlesource.com/kernel/common -b android15-6.6 ack_common
cd ack_common
git fetch --depth=1 origin 170954b20ad9307c64c3ce705b609f50852e65ad
git checkout 170954b20ad9307c64c3ce705b609f50852e65ad

# Build pure GKI kernel (0 MediaTek/device drivers built-in)
cp /path/to/MT6765-GKI-6.6-Kernel/gki_meta/ack_gcc_out.config out/.config
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
make O=out ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc) Image.gz modules_prepare
```

### Step 2: Build the 40 Out-of-Tree MT6765 SoC Modules
```bash
KDIR=/path/to/ack_common/out
CROSS=aarch64-linux-gnu-

# 1) Stage-1 core modules & extra
make -C "$KDIR" M="$PWD/modules/stage1" ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/extra"  ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules

# 2) Combine GKI + Stage-1 Module.symvers for Stage-2
cat "$KDIR/Module.symvers" modules/stage1/Module.symvers modules/extra/Module.symvers > /tmp/s2.symvers

# 3) Stage-2 SoC subsystems, SPM, DSI PHY, cfg80211, MT6631 connectivity
make -C "$KDIR" M="$PWD/modules/stage2"          KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/phy_dsi"  KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/cfg80211" KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/stage2/conn"     KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
make -C "$KDIR" M="$PWD/modules/spm"             KBUILD_EXTRA_SYMBOLS=/tmp/s2.symvers ARCH=arm64 CROSS_COMPILE="$CROSS" -j$(nproc) modules
```

### Step 3: Add Your Device's Board Modules
Add your own device's MIPI DSI panel, touchscreen, accelerometer, and charger `.ko` modules (see our complete reference device implementation at [**Chanyouhi/BF61-Linux6.6-Android17-ROM**](https://github.com/Chanyouhi/BF61-Linux6.6-Android17-ROM)), pack Stage-1 `.ko`s + DTB into `vendor_boot`, and place Stage-2 `.ko`s under `/vendor/lib/modules`.

---

## License / 开源协议
All kernel driver sources in this repository are licensed under **GPL-2.0** (see [`LICENSE`](LICENSE)).
