# MT6765/MT6762 Pure GKI 2.0 (Linux 6.6) Out-of-Tree SoC Platform Modules
# Board-specific peripheral drivers (panels, touch, sensors, chargers, compat bridges)
# belong in your device repository (e.g., BF61-Linux6.6-Android17-ROM/bf61_board_modules).

obj-m += i2c-mt65xx.o
obj-m += mt6577_auxadc.o
obj-m += mtk_thermal.o
mtk_thermal-y := thermal/auxadc_thermal.o
obj-m += mt6765-cpufreq.o

obj-m += mtk-smi.o
obj-m += mtk_iommu.o
obj-m += mtk-cmdq-mailbox.o
mtk-cmdq-mailbox-y := cmdq/mtk-cmdq-mailbox.o cmdq/mtk-cmdq-helper.o
obj-m += mtk-mmsys.o
mtk-mmsys-y := soc/mtk-mmsys.o
obj-m += mtk-mutex.o
mtk-mutex-y := soc/mtk-mutex.o

obj-m += mediatek-drm.o
mediatek-drm-y := drm/mediatek/mtk_disp_aal.o \
                  drm/mediatek/mtk_disp_ccorr.o \
                  drm/mediatek/mtk_disp_color.o \
                  drm/mediatek/mtk_disp_gamma.o \
                  drm/mediatek/mtk_disp_merge.o \
                  drm/mediatek/mtk_disp_ovl.o \
                  drm/mediatek/mtk_disp_ovl_adaptor.o \
                  drm/mediatek/mtk_disp_rdma.o \
                  drm/mediatek/mtk_drm_crtc.o \
                  drm/mediatek/mtk_drm_ddp_comp.o \
                  drm/mediatek/mtk_drm_drv.o \
                  drm/mediatek/mtk_drm_gem.o \
                  drm/mediatek/mtk_drm_plane.o \
                  drm/mediatek/mtk_dsi.o \
                  drm/mediatek/mtk_dpi.o \
                  drm/mediatek/mtk_ethdr.o \
                  drm/mediatek/mtk_mdp_rdma.o
obj-m += pwm-mtk-disp.o

obj-m += phy-mtk-tphy.o
phy-mtk-tphy-y := phy/phy-mtk-tphy.o

obj-m += musb_hdrc.o
musb_hdrc-y := musb/musb_core.o musb/musb_host.o musb/musb_gadget.o \
               musb/musb_gadget_ep0.o musb/musb_virthub.o musb/musbhsdma.o \
               musb/musb_trace.o musb/musb_debugfs.o
obj-m += mediatek_musb.o
mediatek_musb-y := musb/mediatek.o

obj-m += snd-soc-mt6357.o
snd-soc-mt6357-y := audio/codecs/mt6357.o
obj-m += snd-soc-mt6765-afe.o
snd-soc-mt6765-afe-y := audio/mt6765/mt6765-afe-pcm.o \
                        audio/common/mtk-afe-platform-driver.o \
                        audio/common/mtk-afe-fe-dai.o
obj-m += snd-soc-mt6765-mt6357.o
snd-soc-mt6765-mt6357-y := audio/mt6765/mt6765-mt6357.o \
                           audio/common/mtk-soundcard-driver.o

# PowerVR Rogue GE8320 GPU DDK (subdir Kbuild)
obj-m += pvr/

ccflags-y += -I$(src)/musb
ccflags-y += -I$(src)/audio/common -I$(src)/audio/mt6765
ccflags-y += -I$(src)/drm/mediatek
ccflags-y += -DCONFIG_DRM_MEDIATEK=1
CFLAGS_musb_trace.o := -I$(src)/musb

ccflags-y += -DCONFIG_USB_MUSB_HDRC=1 -DCONFIG_USB_MUSB_DUAL_ROLE=1
ccflags-y += -DCONFIG_USB_MUSB_MEDIATEK=1 -DCONFIG_USB_INVENTRA_DMA=1
ccflags-y += -DCONFIG_MTK_MMSYS=1 -DCONFIG_MTK_CMDQ=1
ccflags-y += -DCONFIG_MTK_SMI=1 -DCONFIG_MTK_IOMMU=1
ccflags-y += -Wno-unused-function -Wno-unused-variable
