# BF61 v2.0 Stage 2: out-of-tree connectivity modules against GKI 6.6.143
MTK_VENDOR := $(abspath $(src)/../../../vendor_headers)
export MTK_VENDOR
export CONFIG_MTK_COMBO=y
export CONFIG_MTK_COMBO_COMM=y
export CONFIG_MTK_COMBO_WIFI=y
export CONFIG_MTK_COMBO_BT=y
export CONFIG_MTK_COMBO_CHIP=CONSYS_6765
export MTK_PLATFORM=mt6765
export MTK_PLATFORM_ID=6765
export BT_PLATFORM=connac1x

#
# Copyright (C) 2015 MediaTek Inc.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#

# Connectivity combo driver
# If KERNELRELEASE is defined, we've been invoked from the
# kernel build system and can use its language.

#
# Rissu changes on 23 October 2024
#
TOP := $(src)
ifeq ($(TARGET_BUILD_VARIANT),)
$(warning TARGET_BUILD_VARIANT is empty! Using default option.)
TARGET_BUILD_VARIANT := user
endif
WMT_SRC_FOLDER := $(TOP)/common

export TOP WMT_SRC_FOLDER TARGET_BUILD_VARIANT
# vendor port warning policy: this 4.19 out-of-tree stack is not -Werror clean
# (mostly missing prototypes / fall-through in vendor code).  Scoped to this
# directory only; do not copy elsewhere.
subdir-ccflags-y += -DCONFIG_MACH_MT6765=1 -I$(MTK_VENDOR)/include
subdir-ccflags-y += -D__NO_FORTIFY
subdir-ccflags-y += -DCONFIG_MTK_COMBO=1 -DCONFIG_MTK_COMBO_COMM=1 -DCONFIG_MTK_COMBO_WIFI=1 -DCONFIG_MTK_COMBO_BT=1
subdir-ccflags-y += -Wno-missing-prototypes -Wno-implicit-fallthrough
subdir-ccflags-y += -Wno-strict-prototypes  -Wno-unused-variable -Wno-array-bounds -Wno-format
subdir-ccflags-y += 
subdir-ccflags-y += 
# port: ioremap_nocache() was removed in 5.6; ioremap() is already uncached on arm64.
subdir-ccflags-y += -Dioremap_nocache=ioremap
subdir-ccflags-y += -I$(MTK_VENDOR)/
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/base/power/include
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/clkbuf/src
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/base/power/include/clkbuf_v1/$(MTK_PLATFORM)
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/include/mt-plat/$(MTK_PLATFORM)/include
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/include/mt-plat
ifeq ($(CONFIG_MTK_PMIC_CHIP_MT6359),y)
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/pmic/include/mt6359
endif
ifeq ($(CONFIG_MTK_PMIC_NEW_ARCH),y)
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/pmic/include
endif
subdir-ccflags-y += -I$(srctree) -I$(srctree)/net -I$(srctree)/drivers/mmc/core -I$(MTK_VENDOR)/drivers/mmc/core
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/eccci/$(MTK_PLATFORM)
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/eccci/
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/clk/mediatek/
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/pinctrl/mediatek/
subdir-ccflags-y += -I$(MTK_VENDOR)/drivers/misc/mediatek/power_throttling/

# Do Nothing, move to standalone repo
MODULE_NAME := connadp
obj-m += $(MODULE_NAME).o

$(MODULE_NAME)-objs += common/connectivity_build_in_adapter.o
$(MODULE_NAME)-objs += common/wmt_build_in_adapter.o
$(MODULE_NAME)-objs += power_throttling/adapter.o
$(MODULE_NAME)-objs += power_throttling/core.o
ifeq ($(CONFIG_CONN_PWR_DEBUG),y)
$(MODULE_NAME)-objs += power_throttling/test.o
endif

ifeq ($(CONFIG_MTK_COMBO), y)
ccflags-y += -D CFG_CONNADP_BUILD_IN
endif
$(info $$CONFIG_MTK_COMBO_CHIP is [${CONFIG_MTK_COMBO_CHIP}])
MTK_PLATFORM_ID := $(patsubst CONSYS_%,%,$(subst ",,$(CONFIG_MTK_COMBO_CHIP)))
$(info MTK_PLATFORM_ID is [${MTK_PLATFORM_ID}])

ifneq (,$(filter $(CONFIG_MTK_COMBO_CHIP), "CONSYS_6885" "CONSYS_6893"))
export MTK_COMBO_CHIP=CONNAC2X2_SOC3_0
else ifneq (,$(filter $(CONFIG_MTK_COMBO_CHIP), "CONSYS_6779" "CONSYS_6873" "CONSYS_6853"))
export MTK_COMBO_CHIP=CONNAC2X2
else
export MTK_COMBO_CHIP=CONNAC
export BT_PLATFORM=connac1x
endif

# for gen4m options
export CONFIG_MTK_COMBO_WIFI_HIF=axi
export WLAN_CHIP_ID=$(MTK_PLATFORM_ID)
export MTK_ANDROID_WMT=y
export MTK_ANDROID_EMI=y
export ADAPTOR_OPTS=$(MTK_COMBO_CHIP)

WLAN_IP_SET_1_SERIES := 6765 6761 6885 6893
WLAN_IP_SET_2_SERIES := 3967 6785
WLAN_IP_SET_3_SERIES := 6779 6873 6853

ifneq ($(filter $(WLAN_IP_SET_3_SERIES), $(WLAN_CHIP_ID)),)
$(info WIFI_IP_SET is 3)
export WIFI_IP_SET=3
else ifneq ($(filter $(WLAN_IP_SET_2_SERIES), $(WLAN_CHIP_ID)),)
$(info WIFI_IP_SET is 2)
export WIFI_IP_SET=2
else
$(info WIFI_IP_SET is 1)
export WIFI_IP_SET=1
endif

obj-m += common/
obj-m += wlan/adaptor/
obj-m += wlan/core/gen4m/
# no GPS module in TASK_06

# For FM built-in mode
# for fmradio options
FM_CHIP_ID := $(patsubst CONSYS_%,%,$(subst ",,$(CONFIG_MTK_COMBO_CHIP)))
$(info FM_CHIP_ID is [${FM_CHIP_ID}])

ifneq (,$(filter $(CONFIG_MTK_COMBO_CHIP), "CONSYS_6885"))
export CFG_BUILD_CONNAC2=true
else
export CFG_BUILD_CONNAC2=false
endif

FM_SOC_CHIPS  := 6580 6570 0633
FM_6627_CHIPS := 6572 6582 6592 8127 6752 0321 0335 0337 6735 8163 6755 0326 6757 6763 6739 6625
FM_6630_CHIPS := 6630 8167
FM_6631_CHIPS := 6758 6759 6771 6775 6765 6761 3967 6797 6768 6785 8168
FM_6632_CHIPS := 6632
FM_6635_CHIPS := 6885 6873 6893
FM_6631_6635_CHIPS := 6779 6853

ifneq ($(filter $(FM_SOC_CHIPS), $(FM_CHIP_ID)),)
FM_CHIP := soc
else ifneq ($(filter $(FM_6627_CHIPS), $(FM_CHIP_ID)),)
FM_CHIP := mt6627
else ifneq ($(filter $(FM_6630_CHIPS), $(FM_CHIP_ID)),)
FM_CHIP := mt6630
else ifneq ($(filter $(FM_6631_CHIPS), $(FM_CHIP_ID)),)
FM_CHIP := mt6631
else ifneq ($(filter $(FM_6632_CHIPS), $(FM_CHIP_ID)),)
FM_CHIP := mt6632
else ifneq ($(filter $(FM_6635_CHIPS), $(FM_CHIP_ID)),)
ifeq ($(strip $(MTK_CONSYS_ADIE)), MT6631)
FM_CHIP := mt6631
else
FM_CHIP := mt6635
endif
else
ifeq ($(strip $(MTK_COMBO_CHIP)), MT6632)
FM_CHIP := mt6632
else ifeq ($(strip $(MTK_COMBO_CHIP)), MT6627)
FM_CHIP := mt6627
else ifeq ($(strip $(MTK_COMBO_CHIP)), MT6630)
FM_CHIP := mt6630
endif
endif

export CFG_FM_CHIP_ID=$(FM_CHIP_ID)
export CFG_FM_CHIP=$(FM_CHIP)
$(info CFG_FM_CHIP_ID is [${CFG_FM_CHIP_ID}])
$(info CFG_FM_CHIP is [${CFG_FM_CHIP}])
$(info CFG_BUILD_CONNAC2 is [${CFG_BUILD_CONNAC2}])

# obj-y += fmradio/   # FM: not part of the Wi-Fi bring-up, needs CONFIG_MTK_FM_CHIP
obj-m += bt/mt66xx/wmt/