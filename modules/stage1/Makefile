obj-m += clk-mtk-bf61.o
obj-m += pinctrl-mt6765-bf61.o
obj-m += mtk-pm-domains.o
obj-m += mtk-pmic-wrap.o
obj-m += mt6397-core.o
obj-m += mt6357-regulator.o
obj-m += rtc-mt6397.o
obj-m += mtk-pmic-keys.o
obj-m += mtk_wdt.o
obj-m += mtk-sd.o
obj-m += 8250_mtk.o

clk-mtk-bf61-y := clk/clk-mtk.o clk/clk-gate.o clk/clk-mux.o clk/clk-pll.o \
                  clk/clk-pllfh.o clk/clk-fhctl.o clk/reset.o \
                  clk/clk-mt6765.o clk/clk-mt6765-mm.o clk/clk-mt6765-audio.o clk/clk-mt6765-img.o clk/clk-mt6765-cam.o clk/clk-mt6765-vcodec.o clk/clk-mt6765-mipi0a.o

pinctrl-mt6765-bf61-y := pinctrl/mtk-eint.o pinctrl/pinctrl-mtk-common-v2.o \
                         pinctrl/pinctrl-paris.o pinctrl/pinctrl-mt6765.o

mtk-pm-domains-y := pmdomain/mtk-pm-domains.o pmdomain/license.o
mtk-pmic-wrap-y := pmic_wrap/mtk-pmic-wrap.o
mt6397-core-y := mfd/mt6397-core.o mfd/mt6397-irq.o mfd/mt6358-irq.o
mt6357-regulator-y := regulator/mt6357-regulator.o
rtc-mt6397-y := rtc/rtc-mt6397.o
mtk-pmic-keys-y := keys/mtk-pmic-keys.o
mtk_wdt-y := wdt/mtk_wdt.o
mtk-sd-y := mmc/mtk-sd.o  
8250_mtk-y := serial/8250_mtk.o

ccflags-y += -Wno-unused-function
# Vendor-only pin controller option: mtk-eint.h selects real vs. stub EINT
# helpers with IS_ENABLED(CONFIG_EINT_MTK).  Stage 1 always ships the real
# mtk-eint.c, so define it for this out-of-tree build only (not KMI).
ccflags-y += -DCONFIG_EINT_MTK=1
