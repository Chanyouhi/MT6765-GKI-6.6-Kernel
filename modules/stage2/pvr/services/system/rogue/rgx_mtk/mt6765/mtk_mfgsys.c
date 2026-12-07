// SPDX-License-Identifier: GPL-2.0
/*
 * Clean Mainline Linux 6.6 Platform Layer for MediaTek MT6765 PowerVR GE8320
 * (Famue BF61: 0x13000000, GIC_SPI 259, MFG_CFG 0x13ffe000, 460MHz MFGPLL)
 */
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include "mtk_mfgsys.h"

#define MT6765_MFG_CFG_PHYS  0x13ffe000UL
#define MT6765_MFG_CFG_SIZE  0x1000UL
#define MFG_CG_CON           0x00
#define MFG_CG_CLR           0x08

static void __iomem *g_mfg_cfg;
static struct clk *g_mfg_clk;

static void mt6765_ungate_bg3d(void)
{
	if (!g_mfg_cfg)
		return;
	if (readl(g_mfg_cfg + MFG_CG_CON) & BIT(0))
		writel(BIT(0), g_mfg_cfg + MFG_CG_CLR);
}

PVRSRV_ERROR MTKMFGSystemInit(void)
{
	return PVRSRV_OK;
}

void MTKMFGSystemDeInit(void)
{
}

void MTKFWDump(void)
{
}

PVRSRV_ERROR MTKDevPrePowerState(IMG_HANDLE hSysData,
				 PVRSRV_DEV_POWER_STATE eNewPowerState,
				 PVRSRV_DEV_POWER_STATE eCurrentPowerState,
				 IMG_BOOL bForced)
{
	if (eNewPowerState == PVRSRV_DEV_POWER_STATE_ON)
		mt6765_ungate_bg3d();
	return PVRSRV_OK;
}

PVRSRV_ERROR MTKDevPostPowerState(IMG_HANDLE hSysData,
				  PVRSRV_DEV_POWER_STATE eNewPowerState,
				  PVRSRV_DEV_POWER_STATE eCurrentPowerState,
				  IMG_BOOL bForced)
{
	return PVRSRV_OK;
}

PVRSRV_ERROR MTKSystemPrePowerState(PVRSRV_SYS_POWER_STATE eNewPowerState)
{
	if (eNewPowerState == PVRSRV_SYS_POWER_STATE_ON)
		mt6765_ungate_bg3d();
	return PVRSRV_OK;
}

PVRSRV_ERROR MTKSystemPostPowerState(PVRSRV_SYS_POWER_STATE eNewPowerState)
{
	return PVRSRV_OK;
}

PVRSRV_ERROR MTKRGXDeviceInit(PVRSRV_DEVICE_CONFIG *psDevConfig)
{
	struct device *dev = psDevConfig ? (struct device *)psDevConfig->pvOSDevice : NULL;

	if (dev) {
		/* PowerVR GE8320 on MT6765 requires 32-bit addressable DMA buffers! */
		int ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
		if (ret)
			dev_warn(dev, "MT6765 PVR: dma_set_mask_and_coherent(32) failed: %d\n", ret);

		g_mfg_clk = devm_clk_get_optional(dev, "mfg");
		if (!IS_ERR_OR_NULL(g_mfg_clk))
			clk_prepare_enable(g_mfg_clk);
		else
			g_mfg_clk = NULL;
	}

	g_mfg_cfg = ioremap(MT6765_MFG_CFG_PHYS, MT6765_MFG_CFG_SIZE);
	mt6765_ungate_bg3d();
	pr_info("MT6765 PVR: MFG_CFG mapped, BG3D ungated (CG_CON=0x%x)\n",
		g_mfg_cfg ? readl(g_mfg_cfg + MFG_CG_CON) : 0xdeadbeef);
	return PVRSRV_OK;
}

void MTKRGXDeviceDeInit(PVRSRV_DEVICE_CONFIG *psDevConfig)
{
	if (g_mfg_cfg) {
		iounmap(g_mfg_cfg);
		g_mfg_cfg = NULL;
	}
	if (g_mfg_clk) {
		clk_disable_unprepare(g_mfg_clk);
		g_mfg_clk = NULL;
	}
}

bool (*mtk_get_gpu_memory_usage_fp)(unsigned int *pMemUsage);
bool (*mtk_dump_gpu_memory_usage_fp)(void);
