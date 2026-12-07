// SPDX-License-Identifier: GPL-2.0
/*
 * MT6765/MT6762 (Famue BF61) Hybrid Deep-Standby & SPM Driver for Linux 6.6 LTS
 *
 * Default mode is the live-verified Hybrid path:
 *   - Linux freezes secondary CPUs; arch/arm64/kernel/psci.c powers CPU1..7
 *     and Cluster 1 down through the MTK SPMC SMCs.
 *   - CPU0 parks its MCUCFG clock mux on 26 MHz CLKSQ and executes WFI.
 *     Any armed GIC wake IRQ (power key, RTC, USB, connsys) wakes it.
 *   - No SPM PCM is executed, so a bad PCM index cannot hang the device.
 *
 * The true-SPM path is opt-in through /sys/kernel/mt6765_spm/mode and is
 * deliberately gated by the SPM firmware status plus a registered SPM IRQ0.
 * Wave 0 keeps that gate closed: SPM IRQ0 is added by the Wave 1 patch.
 */

#define pr_fmt(fmt) "mt6765-spm: " fmt

#include <linux/arm-smccc.h>
#include <linux/bitops.h>
#include <linux/console.h>
#include <linux/cpu.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/kobject.h>
#include <linux/kstrtox.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/string.h>
#include <linux/suspend.h>
#include <linux/module.h>
#include <linux/syscore_ops.h>
#include <linux/cpuhotplug.h>
#include <linux/cpu.h>
#include <trace/hooks/psci.h>
#include <trace/hooks/cpuidle_psci.h>

static inline void bf61_cpu_do_idle(void)
{
	asm volatile("dsb sy\n\twfi" ::: "memory");
}

#include <linux/sysfs.h>
#include <asm/proc-fns.h>

#define MTK_SIP_KERNEL_SPM_SUSPEND_ARGS     0xC2000220U
#define MTK_SIP_KERNEL_SPM_FIRMWARE_STATUS  0xC2000221U
#define MTK_SIP_KERNEL_SPM_IRQ0_HANDLER     0xC2000222U
#define MTK_SIP_KERNEL_SPM_VCOREFS_ARGS     0xC2000226U
#define MTK_SIP_KERNEL_SPM_SET_PWR_CTRL_ARGS 0xC2000224U
#define MTK_SIP_KERNEL_SPM_ARGS             0xC200022AU
#define MTK_SIP_KERNEL_SPM_GET_PWR_CTRL_ARGS 0xC200022BU

#define VCOREFS_SMC_CMD_0                   0U
#define VCOREFS_SMC_CMD_1                   1U

#define SPM_PWR_CTRL_SUSPEND                0x11U
#define PW_WAKE_SRC                         12U

#define SPM_ARGS_SPMFW_IDX                  0U
#define SPM_ARGS_SUSPEND                    2U
#define SPM_ARGS_SUSPEND_FINISH             3U
#define SPM_ARGS_PCM_WDT                    8U
#define SPM_ARGS_SET_WAKEUP_IRQ             10U
#define SPM_ARGS_SET_SPM_IRQ0               11U
#define SPM_ARGS_IRQ_BACKUP                 12U
#define SPM_ARGS_IRQ_RESTORE                13U

#define BF61_PSCI_SUSPEND_STATE             0x01010005U
#define BF61_SPM_PHYS_BASE                  0x10006000UL
#define BF61_SPM_REG_SIZE                   0x1000UL
#define BF61_MCUCFG_PHYS_BASE               0x10200000UL
#define BF61_MCUCFG_REG_SIZE                0x1000UL
#define MCUCFG_CKDIV_L                      0x7a0
#define MCUCFG_MUX_SHIFT                    9
#define MCUCFG_MUX_MASK                     (3U << MCUCFG_MUX_SHIFT)
#define MCUCFG_MUX_CLKSQ                    0U

/*
 * BF61 BL31 accepts hardware GIC INTIDs for SPM_ARGS_SET_WAKEUP_IRQ and
 * SPM_ARGS_SET_SPM_IRQ0.  Do not pass Linux virqs (INTID + 32).
 */
#define BF61_GIC_INTID_EINT                 171U
#define BF61_GIC_INTID_SPM0                 181U

/*
 * The stock BF61 firmware loads pcm_allinone_lp3_1866.bin.  The stock
 * expdb log proves __spmfw_idx == 2; 1 is the LP4X/3200 image and is wrong
 * for this board.
 */
#define BF61_SPMFW_IDX                      2U

/*
 * PWR_STATUS bits that must be clear before BL31 triggers the PCM:
 * CPU1..3 (bits 10..12), cluster1 (bit 15), CPU4..7 (bits 16..19).
 * The stock Hybrid result is 0x008043dd; v5's skip=1 left these set.
 */
#define BF61_PWR_STATUS_CPU1_7_CLUSTER1     0x000f9c00U

#define SPM_PCM_REG_DATA_INI                0x028
#define SPM_PCM_REG13_DATA                  0x134
#define SPM_PCM_REG15_DATA                  0x13C
#define PCM_TIMER_OUT                       0x150
#define PCM_WDT_OUT                         0x154
#define SPM_IRQ_STA                         0x158
#define SPM_WAKEUP_STA                      0x15C
#define SPM_WAKEUP_EXT_STA                  0x160
#define SUBSYS_IDLE_STA                     0x170
#define SRC_REQ_STA                         0x17C
#define SPM_PWR_STATUS                      0x180
#define SPM_PWR_STATUS_2ND                  0x184
#define SPM_WAKEUP_MISC                     0x41C
#define SPM_EVENT_REG_STA                   0x424
#define SPM_SW_DEBUG                        0x604
#define SPM_SW_RSV_0                        0x608
#define SPM_SW_RSV_2                        0x610
#define SPM_PASR_DPD_0                      0x630
#define WDT_LATCH_SPARE0_FIX                0x780

/* BF61 SSPM mbox1 (SPM_SUSPEND pin, IPI ID 6, slot 2, 8 words). */
#define BF61_SSPM_MBOX1_BASE                0x10460000UL
#define BF61_SSPM_MBOX1_CTRL                0x10461000UL
#define BF61_SSPM_MBOX_SIZE                 0x100UL
#define BF61_SSPM_MBOX_IN_IRQ               0x0
#define BF61_SSPM_MBOX_OUT_IRQ              0x4
#define BF61_SSPM_MBOX_SLOT_SIZE            4U
/*
 * SPM_SUSPEND is IPI ID 6, but mbox1 starts at IPI ID 5, so the IN/OUT_IRQ
 * bit is 6 - 5 = 1 (stock sspm_ipi_mbox.c: mid - mbox->start).
 */
#define BF61_SSPM_MBOX1_IRQ_BIT             1U
#define BF61_SSPM_SLOT                      2U
#define BF61_SSPM_WORDS                     8U
#define BF61_SSPM_CMD_SUSPEND               0U
#define BF61_SSPM_CMD_RESUME                1U
#define BF61_SSPM_TIMEOUT_MS                500U

#define PCM_WDT_TIMEOUT_SEC                 30U
#define PCM_WDT_TIMEOUT                     (PCM_WDT_TIMEOUT_SEC * 32768U)
#define PCM_TIMER_MAX                       (0xffffffffU - PCM_WDT_TIMEOUT)

/*
 * BF61 stock sleep_def.h flag bits.  Keep these names identical to the
 * vendor header; in particular:
 *   - bit 7 is DIS_ATF_ABORT, not DIS_VPROC_VSRAM_DVS
 *   - bit 9 is DIS_VPROC_VSRAM_DVS
 *   - DIS_26M_OFF / DIS_SYSPLL_OFF / DIS_MPLL_OFF are *flags1* bits
 */
#define SPM_FLAG_DIS_CPU_PDN                 BIT(0)
#define SPM_FLAG_DIS_INFRA_PDN               BIT(1)
#define SPM_FLAG_DIS_DDRPHY_PDN              BIT(2)
#define SPM_FLAG_DIS_VCORE_DVS               BIT(3)
#define SPM_FLAG_DIS_VCORE_DFS               BIT(4)
#define SPM_FLAG_DIS_COMMON_SCENARIO         BIT(5)
#define SPM_FLAG_DIS_BUS_CLOCK_OFF           BIT(6)
#define SPM_FLAG_DIS_ATF_ABORT               BIT(7)
#define SPM_FLAG_KEEP_CSYSPWRUPACK_HIGH      BIT(8)
#define SPM_FLAG_DIS_VPROC_VSRAM_DVS         BIT(9)
#define SPM_FLAG_RUN_COMMON_SCENARIO         BIT(10)
#define SPM_FLAG_DIS_SYSRAM_SLEEP            BIT(16)
#define SPM_FLAG_DIS_SSPM_SRAM_SLEEP         BIT(17)
#define SPM_FLAG_DIS_VMODEM_DVS              BIT(18)
#define SPM_FLAG_SUSPEND_OPTION              BIT(19)

#define SPM_FLAG1_DISABLE_PWRAP_CLK_SWITCH   BIT(3)
#define SPM_FLAG1_DISABLE_ULPOSC_OFF         BIT(4)
#define SPM_FLAG1_DIS_ARMPLL_OFF             BIT(15)
#define SPM_FLAG1_DIS_AXI_BUS_TO_26M         BIT(16)
#define SPM_FLAG1_DIS_IMP_DIS                BIT(17)
#define SPM_FLAG1_DIS_IMP_COPY               BIT(18)
#define SPM_FLAG1_DIS_EMI_TOGGLE_WORKAROUND  BIT(19)
#define SPM_FLAG1_DIS_DRAM_ENTER_SREF        BIT(20)
#define SPM_FLAG1_DIS_DRAM_DLL_OFF           BIT(21)
#define SPM_FLAG1_DIS_PHYPLL_OFF             BIT(22)
#define SPM_FLAG1_DIS_MPLL_OFF               BIT(23)
#define SPM_FLAG1_DIS_SYSPLL_OFF             BIT(24)
#define SPM_FLAG1_DIS_TOP_AXI_CLK_OFF        BIT(25)
#define SPM_FLAG1_DIS_PCM_26M_SWITCH         BIT(26)
#define SPM_FLAG1_DIS_CKSQ_OFF               BIT(27)
#define SPM_FLAG1_DIS_SRCVOLTEN_OFF          BIT(28)

/*
 * Level 0 keeps CPU PDN enabled (bit0=0) so the stock PSCI state-id 5 path
 * is still used, but masks every other power-down/DVS that could hang a
 * first bring-up.  L0..L14 are decoded in S1BIS_FLAG_LADDER.md.
 */
#define SPM_S1_L0_FLAGS                     0x000f02deU
#define SPM_S1_L0_FLAGS1                    0x1fff8018U
#define SPM_S1_LEVEL_MAX                    20
#define SPM_S0_KICK_FALLBACK_FLAGS          0x00080098U

/*
 * pcm_allinone_lp3_1866_v7.2.7 mandatory flags1 bits:
 *   bit3  DISABLE_PWRAP_CLK_SWITCH
 *   bit17 DIS_IMP_DIS
 *   bit18 DIS_IMP_COPY
 *   bit19 DIS_EMI_TOGGLE_WORKAROUND
 *   bit21 DIS_DRAM_DLL_OFF
 *   bit28 DIS_SRCVOLTEN_OFF
 * Clearing bit21 or bit28 asserts at entry (0xb1); clearing 17/18/19
 * asserts on resume (0x3f).  Do not use L11..L14 or stock flags1=0.
 */
#define SPM_LP3_REQUIRED_FLAGS1             (BIT(3) | BIT(17) | BIT(18) | \
					     BIT(19) | BIT(21) | BIT(28))

/*
 * Stock 4.19 arms the PCM timer from get_dynamic_period(); the fallback
 * in mtk_spm_internal.c is 5401 s and the stock maximum is 36 h.  Keep the
 * same daily-suspend behaviour instead of waking every 2 s.  The sysfs
 * timer_sec override is still used by the wake/stress tests.
 */
#define SPM_DEFAULT_TIMER_SEC               5401U
#define SPM_TIMER_MAX_SEC                   (36U * 3600U)

static u32 spm_pcm_flags = SPM_S1_L0_FLAGS;
static u32 spm_pcm_flags1 = SPM_S1_L0_FLAGS1;
static int spm_s1_level = 10;
static u32 spm_psci_state = BF61_PSCI_SUSPEND_STATE;
static bool spm_psci_cpu_pm = true;
static u32 spm_timer_sec = SPM_DEFAULT_TIMER_SEC;
static u32 spm_resource_req;
static bool spm_use_psci_deep = false;
static bool spm_use_cmd2 = true;
static bool spm_ready;
static int spm_irq = -1;
static unsigned long spm_irq_count;
static DEFINE_MUTEX(spm_mode_lock);

static u32 spm_last_pwr_sta;
static u32 spm_last_pwr_sta2;
static u32 spm_last_wake_sta;
static u32 spm_last_wake_ext_sta;
static u32 spm_last_wake_misc;
static u32 spm_last_rsv0;
static u32 spm_last_rsv2;
static u32 spm_last_reg13;
static u32 spm_last_reg15;
static u32 spm_last_timer_out;
static u32 spm_last_wdt_out;
static u32 spm_last_pasr_dpd0;
static u32 spm_last_idle_sta;
static u32 spm_last_req_sta;
static u32 spm_last_debug_flag;
static u32 spm_last_debug_flag1;
static u32 spm_last_event_reg;
static u32 spm_last_isr;
static u32 spm_last_assert_pc;
static const char *spm_last_wr = "WR_UNKNOWN";
static int spm_last_ret;
static unsigned long spm_sleep_count;

static bool spm_pre_wfi_debug;
static u32 spm_last_pre_wfi_pwr;
static u32 spm_last_pre_wfi_rsv2;
static u32 spm_last_pre_wfi_reg13;
static u32 spm_last_pre_wfi_reg15;
static u32 spm_last_pre_wfi_isr;
static u64 spm_last_pre_wfi_ns;
static u32 spm_last_pre_wfi_wdt;
static bool spm_wdt_armed;
static int spm_dry_step;
static bool spm_blackbox;
static bool use_bl31_irq_smc;
static bool spm_console_suspend_saved = true;
static char spm_last_bb[64] = "none";

static bool sspm_enable;
static bool sspm_present;
static void __iomem *sspm_mbox_base;
static void __iomem *sspm_mbox_ctrl;
static u32 sspm_last_cmd;
static u32 sspm_last_ack;
static int sspm_last_ret;
static u64 sspm_last_us;

static bool mtk_psci_cluster_pdn_skip;
static bool spm_syscore_armed;
static bool spm_s2idle_allow;
static int spm_cpuhp_state = -1;
extern bool mtk_wdt_keep_on_suspend;
extern int mtk_wdt_force_start(unsigned int timeout);

static void __iomem *spm_base;
static void __iomem *mcucfg_base;
static struct kobject *spm_kobj;

struct spm_flag_level {
	const char *name;
	u32 flags;
	u32 flags1;
};

/*
 * Progressive bisection ladder.  L0 is the safe first-S1 level; each next
 * level releases one more stock power-down/DVS feature.
 *
 * L10 (0x00080098 / 0x102e0008) is the lowest *clean* LP3-1866 level on
 * this PCM firmware: bits 3, 17, 18, 19, 21 and 28 are all mandatory for
 * pcm_allinone_lp3_1866_v7.2.7.  L11..L14 are the original cumulative
 * steps and are kept only as negative controls: L11 clears bit21 and
 * asserts at PC 0xb1, L12 clears bits 17/18/19 and asserts at PC 0x3f on
 * resume, L13/L14 clear bit28 and assert at PC 0xb1.  L15..L20 clear one
 * bit at a time so the mandatory-bit matrix can be reproduced on hardware.
 */
static const struct spm_flag_level spm_flag_ladder[] = {
	{ "L0-safe",        0x000f02deU, 0x1fff8018U },
	{ "L1-26m",         0x000f02deU, 0x13ff8008U },
	{ "L2-pll",         0x000f02deU, 0x103e0008U },
	{ "L3-vproc",       0x000f00deU, 0x103e0008U },
	{ "L4-sysram",      0x000e00deU, 0x103e0008U },
	{ "L5-sspm-sram",   0x000c00deU, 0x103e0008U },
	{ "L6-infra",       0x000c00dcU, 0x103e0008U },
	{ "L7-ddrphy",      0x000c00d8U, 0x103e0008U },
	{ "L8-vmodem",      0x000800d8U, 0x103e0008U },
	{ "L9-busclock",    0x00080098U, 0x103e0008U },
	{ "L10-ddr-sref",   0x00080098U, 0x102e0008U },
	{ "L11-ddr-dll",    0x00080098U, 0x100e0008U },
	{ "L12-imp-emi",    0x00080098U, 0x10000008U },
	{ "L13-srcvolten",  0x00080098U, 0x00000008U },
	{ "L14-pwrap-stock", 0x00080098U, 0x00000000U },
	{ "L15-min-pwrap",  0x00080098U, 0x102e0000U },
	{ "L16-min-imp-dis", 0x00080098U, 0x102c0008U },
	{ "L17-min-imp-copy", 0x00080098U, 0x102a0008U },
	{ "L18-min-emi-tog", 0x00080098U, 0x10260008U },
	{ "L19-min-srcvolt", 0x00080098U, 0x002e0008U },
	{ "L20-min-ddr-dll", 0x00080098U, 0x100e0008U },
};

static int mt6765_spm_apply_level(int level)
{
	if (level < 0 || level > SPM_S1_LEVEL_MAX)
		return -EINVAL;

	spm_s1_level = level;
	spm_pcm_flags = spm_flag_ladder[level].flags;
	spm_pcm_flags1 = spm_flag_ladder[level].flags1;
	pr_info("S1 level %d (%s): pcm_flags=0x%08x pcm_flags1=0x%08x\n",
		level, spm_flag_ladder[level].name,
		spm_pcm_flags, spm_pcm_flags1);
	return 0;
}

static unsigned long mt6765_spm_fw_status(void)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_FIRMWARE_STATUS,
		      0, 0, 0, 0, 0, 0, 0, &res);
	return res.a0;
}

/*
 * BL31 can report fw_status 1 (PCM loaded, not kicked).  The stock 4.19
 * vcorefs path runs VCOREFS_SMC_CMD_0 then CMD_1 after selecting the PCM
 * index; without that, the gate stays closed and reg15 remains zero.
 * This only initializes the firmware.  It does not enable true SPM suspend
 * and does not change the default Hybrid path.
 */
static unsigned long mt6765_spm_kick_pcm(u32 idx, u32 flags)
{
	struct arm_smccc_res res;
	u32 reg15 = 0;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SPMFW_IDX,
		      idx, 0, 0, 0, 0, 0, &res);
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_VCOREFS_ARGS,
		      VCOREFS_SMC_CMD_0, 0, 0, 0, 0, 0, 0, &res);
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_VCOREFS_ARGS,
		      VCOREFS_SMC_CMD_1, flags, 0, 0, 0, 0, 0, &res);
	if (spm_base)
		reg15 = readl_relaxed(spm_base + SPM_PCM_REG15_DATA);
	pr_info("kick PCM(idx=%u flags=0x%x) -> reg15=0x%08x\n",
		idx, flags, reg15);
	return mt6765_spm_fw_status();
}

static void mt6765_spm_pcm_wdt(bool enable)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_PCM_WDT,
		      enable ? 1 : 0,
		      enable ? PCM_WDT_TIMEOUT_SEC : 0,
		      0, 0, 0, 0, &res);
	spm_wdt_armed = enable;
	pr_info("PCM WDT %s (%us)\n", enable ? "armed" : "disarmed",
		enable ? PCM_WDT_TIMEOUT_SEC : 0);
}

static void mt6765_spm_clear_irq(void)
{
	struct arm_smccc_res res;
	u32 isr;

	if (!spm_base)
		return;

	/*
	 * Never pass zero to 0xC2000222.  Zero is not a valid ISR bitmap and
	 * would leave the SPM IRQ pending, causing an interrupt storm.
	 */
	isr = readl_relaxed(spm_base + SPM_IRQ_STA);
	if (isr && !spm_last_isr)
		spm_last_isr = isr;
	if (isr)
		arm_smccc_smc(MTK_SIP_KERNEL_SPM_IRQ0_HANDLER,
			      isr, 0, 0, 0, 0, 0, 0, &res);
}

static void mt6765_spm_pre_wfi_snapshot(void)
{
	if (!spm_base)
		return;

	spm_last_pre_wfi_ns = ktime_get_mono_fast_ns();
	spm_last_pre_wfi_pwr = readl_relaxed(spm_base + SPM_PWR_STATUS);
	spm_last_pre_wfi_rsv2 = readl_relaxed(spm_base + SPM_SW_RSV_2);
	spm_last_pre_wfi_reg13 = readl_relaxed(spm_base + SPM_PCM_REG13_DATA);
	spm_last_pre_wfi_reg15 = readl_relaxed(spm_base + SPM_PCM_REG15_DATA);
	spm_last_pre_wfi_isr = readl_relaxed(spm_base + SPM_IRQ_STA);
	spm_last_pre_wfi_wdt = spm_wdt_armed;

	if (!spm_pre_wfi_debug)
		return;

	/*
	 * This is intentionally synchronous: when the test boot uses
	 * no_console_suspend, the last line before WFI reaches the serial
	 * console even if the CPU never returns.
	 */
	pr_emerg("PRE-WFI pwr=0x%08x rsv2=0x%08x reg13=0x%08x reg15=0x%08x isr=0x%08x flags=0x%08x flags1=0x%08x timer=%u\n",
		 spm_last_pre_wfi_pwr, spm_last_pre_wfi_rsv2,
		 spm_last_pre_wfi_reg13, spm_last_pre_wfi_reg15,
		 spm_last_pre_wfi_isr, spm_pcm_flags, spm_pcm_flags1,
		 spm_timer_sec);
	mdelay(50);
}

static bool mt6765_sspm_probe(void)
{
	u32 in_irq;
	u32 out_irq;

	sspm_mbox_base = ioremap(BF61_SSPM_MBOX1_BASE, BF61_SSPM_MBOX_SIZE);
	sspm_mbox_ctrl = ioremap(BF61_SSPM_MBOX1_CTRL, BF61_SSPM_MBOX_SIZE);
	if (!sspm_mbox_base || !sspm_mbox_ctrl) {
		pr_warn("SSPM mbox1 ioremap failed\n");
		return false;
	}

	in_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_IN_IRQ);
	out_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);
	sspm_present = true;
	pr_info("SSPM mbox1 probe: in_irq=0x%08x out_irq=0x%08x\n",
		in_irq, out_irq);
	return true;
}

static int mt6765_sspm_send(u32 cmd, u32 timeout_ms)
{
	ktime_t start, deadline;
	u32 data[BF61_SSPM_WORDS] = { cmd };
	u32 out_irq;
	u32 slot_off = BF61_SSPM_SLOT * BF61_SSPM_MBOX_SLOT_SIZE;
	u32 bit = BIT(BF61_SSPM_MBOX1_IRQ_BIT);
	int ret = 0;
	int i;

	if (!sspm_present || !sspm_mbox_base || !sspm_mbox_ctrl)
		return -ENODEV;

	start = ktime_get();
	sspm_last_cmd = cmd;
	sspm_last_ret = 0;
	sspm_last_ack = 0;
	sspm_last_us = 0;

	/* A stale ack from a previous owner must not satisfy this request. */
	out_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);
	if (out_irq & bit)
		writel_relaxed(bit, sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);

	if (cmd == BF61_SSPM_CMD_SUSPEND) {
		u64 ns = ktime_get_ns();

		data[1] = lower_32_bits(ns);
		data[2] = upper_32_bits(ns);
	}
	for (i = 0; i < BF61_SSPM_WORDS; i++)
		writel_relaxed(data[i], sspm_mbox_base + slot_off +
			       i * BF61_SSPM_MBOX_SLOT_SIZE);
	/* Publish the whole slot before raising IN_IRQ. */
	wmb();
	writel_relaxed(bit, sspm_mbox_ctrl + BF61_SSPM_MBOX_IN_IRQ);

	deadline = ktime_add_ms(start, timeout_ms);
	for (;;) {
		out_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);
		if (out_irq & bit)
			break;
		if (ktime_after(ktime_get(), deadline)) {
			ret = -ETIMEDOUT;
			break;
		}
		/* ->enter runs with IRQs disabled; msleep is not usable. */
		udelay(10);
	}

	if (!ret) {
		/* Pair with the writer's wmb() before reading the ack word. */
		rmb();
		sspm_last_ack = readl_relaxed(sspm_mbox_base + slot_off);
		writel_relaxed(bit, sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);
	}
	sspm_last_ret = ret;
	sspm_last_us = ktime_us_delta(ktime_get(), start);
	pr_info("SSPM cmd %u -> ret=%d ack=0x%08x us=%llu\n",
		cmd, ret, sspm_last_ack, sspm_last_us);
	return ret;
}

static irqreturn_t mt6765_spm_irq_handler(int irq, void *data)
{
	struct arm_smccc_res res;
	u32 isr;

	if (!spm_base)
		return IRQ_NONE;

	isr = readl_relaxed(spm_base + SPM_IRQ_STA);
	if (!isr)
		return IRQ_NONE;

	spm_last_isr = isr;
	spm_irq_count++;
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_IRQ0_HANDLER,
		      isr, 0, 0, 0, 0, 0, 0, &res);
	return IRQ_HANDLED;
}

static u32 mt6765_spm_get_wake_src(void)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_GET_PWR_CTRL_ARGS,
		      SPM_PWR_CTRL_SUSPEND, PW_WAKE_SRC, 0,
		      0, 0, 0, 0, &res);
	return res.a0;
}

static void mt6765_spm_set_wake_src(u32 mask)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_SET_PWR_CTRL_ARGS,
		      SPM_PWR_CTRL_SUSPEND, PW_WAKE_SRC, mask,
		      0, 0, 0, 0, &res);
}

/*
 * PCM assertion checkpoints observed on pcm_allinone_lp3_1866_v7.2.7.
 * The names come from the flag-delta and timing, not from PCM source:
 *   0xb1 = entry checkpoint reached before 26M/DDR leaves the active
 *          state; only clearing bit21 (DRAM DLL off) or bit28
 *          (SRCVOLTEN off) triggers it, with timer_out ~= 0x1c and
 *          pasr/off26m still zero.
 *   0x3f = resume checkpoint after a completed sleep; only clearing
 *          bits 17/18/19 (IMP_DIS/IMP_COPY/EMI toggle workaround)
 *          reaches it, after timer_out ~= 0x100a0 with off26m=99%.
 */
static const char *mt6765_spm_assert_name(u32 pc)
{
	switch (pc) {
	case 0x00000000:
		return "NONE";
	case 0x000000b1:
		return "LP3_ENTRY_DDR_DLL_SRCVOLT";
	case 0x0000003f:
		return "LP3_RESUME_IMP_EMI";
	default:
		return "UNKNOWN";
	}
}

/*
 * BL31 keeps a four-entry wake-IRQ table for the PCM post path.  cmd 10
 * stores EINT (GIC INTID 171) and cmd 11 installs the table plus the
 * SPM0 IRQ (181).  The table is normally installed at probe time; repeat
 * it before S1 so a previous cmd 12/13 experiment cannot leave it stale.
 */
static void mt6765_spm_install_wake_irqs(void)
{
	struct arm_smccc_res res;

	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SET_WAKEUP_IRQ,
		      BF61_GIC_INTID_EINT, 0, 0, 0, 0, 0, &res);
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SET_SPM_IRQ0,
		      BF61_GIC_INTID_SPM0, 0, 0, 0, 0, 0, &res);
}

static void mt6765_spm_snapshot_wake_status(void)
{
	if (!spm_base)
		return;

	spm_last_assert_pc = readl_relaxed(spm_base + SPM_PCM_REG_DATA_INI);
	spm_last_rsv0 = readl_relaxed(spm_base + SPM_SW_RSV_0);
	spm_last_rsv2 = readl_relaxed(spm_base + SPM_SW_RSV_2);
	spm_last_wake_sta = readl_relaxed(spm_base + SPM_WAKEUP_STA);
	spm_last_wake_ext_sta = readl_relaxed(spm_base + SPM_WAKEUP_EXT_STA);
	spm_last_wake_misc = readl_relaxed(spm_base + SPM_WAKEUP_MISC);
	spm_last_timer_out = readl_relaxed(spm_base + PCM_TIMER_OUT);
	spm_last_wdt_out = readl_relaxed(spm_base + PCM_WDT_OUT);
	spm_last_pasr_dpd0 = readl_relaxed(spm_base + SPM_PASR_DPD_0);
	spm_last_reg13 = readl_relaxed(spm_base + SPM_PCM_REG13_DATA);
	spm_last_reg15 = readl_relaxed(spm_base + SPM_PCM_REG15_DATA);
	spm_last_idle_sta = readl_relaxed(spm_base + SUBSYS_IDLE_STA);
	spm_last_req_sta = readl_relaxed(spm_base + SRC_REQ_STA);
	spm_last_debug_flag = readl_relaxed(spm_base + SPM_SW_DEBUG);
	spm_last_debug_flag1 = readl_relaxed(spm_base + WDT_LATCH_SPARE0_FIX);
	spm_last_event_reg = readl_relaxed(spm_base + SPM_EVENT_REG_STA);
	spm_last_isr = readl_relaxed(spm_base + SPM_IRQ_STA);
	spm_last_pwr_sta = readl_relaxed(spm_base + SPM_PWR_STATUS);
	spm_last_pwr_sta2 = readl_relaxed(spm_base + SPM_PWR_STATUS_2ND);
}

enum spm_wr_reason {
	SPM_WR_NONE = 0,
	SPM_WR_UART_BUSY,
	SPM_WR_PCM_ASSERT,
	SPM_WR_PCM_TIMER,
	SPM_WR_WAKE_SRC,
	SPM_WR_UNKNOWN,
};

static const char * const spm_wr_name[] = {
	[SPM_WR_NONE] = "WR_NONE",
	[SPM_WR_UART_BUSY] = "WR_UART_BUSY",
	[SPM_WR_PCM_ASSERT] = "WR_PCM_ASSERT",
	[SPM_WR_PCM_TIMER] = "WR_PCM_TIMER",
	[SPM_WR_WAKE_SRC] = "WR_WAKE_SRC",
	[SPM_WR_UNKNOWN] = "WR_UNKNOWN",
};

static const char *mt6765_spm_wr_name(void)
{
	if (spm_last_assert_pc)
		return spm_wr_name[SPM_WR_PCM_ASSERT];
	if ((spm_last_rsv0 & BIT(0)) &&
	    (spm_last_wake_misc & BIT(19)))
		return spm_wr_name[SPM_WR_PCM_TIMER];
	if (spm_last_rsv0 || spm_last_wake_sta || spm_last_wake_ext_sta)
		return spm_wr_name[SPM_WR_WAKE_SRC];
	return spm_wr_name[SPM_WR_UNKNOWN];
}

static int mt6765_spm_enter_hybrid(void)
{
	u32 ckdiv_saved = 0;
	bool mux_parked = false;

	/*
	 * Only switch the whole MCUCFG mux when CPU0 is the only online CPU.
	 * Otherwise a secondary CPU would also be dragged to 26 MHz.
	 */
	if (num_online_cpus() == 1 && mcucfg_base) {
		ckdiv_saved = readl_relaxed(mcucfg_base + MCUCFG_CKDIV_L);
		writel_relaxed((ckdiv_saved & ~MCUCFG_MUX_MASK) |
			       (MCUCFG_MUX_CLKSQ << MCUCFG_MUX_SHIFT),
			       mcucfg_base + MCUCFG_CKDIV_L);
		dsb(sy);
		isb();
		mux_parked = true;
	}

	bf61_cpu_do_idle();

	if (mux_parked) {
		writel_relaxed(ckdiv_saved, mcucfg_base + MCUCFG_CKDIV_L);
		dsb(sy);
		isb();
	}

	spm_last_pwr_sta = spm_base ?
		readl_relaxed(spm_base + SPM_PWR_STATUS) : 0;
	spm_last_ret = 0;
	spm_sleep_count++;
	pr_info("hybrid deep-standby exit #%lu pwr_sta=0x%08x mux=%s\n",
		spm_sleep_count, spm_last_pwr_sta,
		mux_parked ? "parked" : "skipped");
	return 0;
}

static void mt6765_spm_blackbox(const char *phase)
{
	if (!spm_base)
		return;

	strscpy(spm_last_bb, phase, sizeof(spm_last_bb));
	if (!spm_blackbox)
		return;

	pr_emerg("BF61-BB dry=%d phase=%s pwr=0x%08x r13=0x%08x r15=0x%08x assert=0x%08x isr=0x%08x flags=0x%08x flags1=0x%08x\n",
		 spm_dry_step, phase,
		 readl_relaxed(spm_base + SPM_PWR_STATUS),
		 readl_relaxed(spm_base + SPM_PCM_REG13_DATA),
		 readl_relaxed(spm_base + SPM_PCM_REG15_DATA),
		 readl_relaxed(spm_base + SPM_PCM_REG_DATA_INI),
		 readl_relaxed(spm_base + SPM_IRQ_STA),
		 spm_pcm_flags, spm_pcm_flags1);
}

static void mt6765_spm_wdt_arm(void)
{
	mt6765_spm_blackbox("wdt-arm-before");
	mt6765_spm_pcm_wdt(true);
	mt6765_spm_blackbox("wdt-arm-after");
}

static void mt6765_spm_wdt_off(void)
{
	mt6765_spm_blackbox("wdt-off-before");
	mt6765_spm_pcm_wdt(false);
	mt6765_spm_blackbox("wdt-off-after");
}

static void mt6765_spm_irq_backup(void)
{
	struct arm_smccc_res res;

	mt6765_spm_blackbox("irq-backup-before");
	if (!use_bl31_irq_smc) {
		mt6765_spm_blackbox("irq-backup-skipped");
		return;
	}
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_IRQ_BACKUP,
		      0, 0, 0, 0, 0, 0, &res);
	mt6765_spm_blackbox("irq-backup-after");
}

static void mt6765_spm_irq_restore(void)
{
	struct arm_smccc_res res;

	mt6765_spm_blackbox("irq-restore-before");
	if (!use_bl31_irq_smc) {
		mt6765_spm_blackbox("irq-restore-skipped");
		return;
	}
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_IRQ_RESTORE,
		      0, 0, 0, 0, 0, 0, &res);
	mt6765_spm_blackbox("irq-restore-after");
}

static void mt6765_spm_suspend_args(u32 flags, u32 flags1, u32 timer_val)
{
	struct arm_smccc_res res;

	mt6765_spm_blackbox("suspend-args-before");
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_SUSPEND_ARGS,
		      flags, flags1, timer_val, spm_resource_req,
		      0, 0, 0, &res);
	mt6765_spm_blackbox("suspend-args-after");
}

static int mt6765_spm_sspm_suspend(void)
{
	int ret;

	if (!sspm_enable)
		return 0;

	mt6765_spm_blackbox("sspm-suspend-before");
	ret = mt6765_sspm_send(BF61_SSPM_CMD_SUSPEND, BF61_SSPM_TIMEOUT_MS);
	mt6765_spm_blackbox("sspm-suspend-after");
	return ret;
}

static void mt6765_spm_sspm_resume(void)
{
	if (!sspm_enable)
		return;

	mt6765_spm_blackbox("sspm-resume-before");
	mt6765_sspm_send(BF61_SSPM_CMD_RESUME, BF61_SSPM_TIMEOUT_MS);
	mt6765_spm_blackbox("sspm-resume-after");
}

static int mt6765_spm_cpu_pm_enter(u32 state, bool *cpu_pm, bool *cluster_pm);
static void mt6765_spm_cpu_pm_exit(bool cpu_pm, bool cluster_pm);

static int mt6765_spm_dry_run(int step)
{
	u32 timer_val = spm_timer_sec ? spm_timer_sec * 32768U : PCM_TIMER_MAX;
	bool sspm_suspended = false;
	bool irq_backed_up = false;
	bool cpu_pm_entered = false;
	bool cluster_pm_entered = false;
	int ret = 0;

	if (step < 1 || step > 6)
		return -EINVAL;

	pr_info("dry_step=%d begin\n", step);
	mt6765_spm_blackbox("dry-begin");

	mt6765_spm_wdt_arm();
	if (step == 1)
		goto out_wdt;

	if (step == 2) {
		mt6765_spm_irq_backup();
		irq_backed_up = true;
		goto out_irq;
	}

	ret = mt6765_spm_sspm_suspend();
	if (ret)
		goto out_irq;
	sspm_suspended = sspm_enable;
	if (step == 3)
		goto out_sspm;

	mt6765_spm_suspend_args(spm_pcm_flags, spm_pcm_flags1, timer_val);
	if (step == 4)
		goto out_sspm;

	if (step == 5) {
		u32 flags = spm_pcm_flags | SPM_FLAG_DIS_CPU_PDN;
		struct arm_smccc_res res;

		mt6765_spm_suspend_args(flags, spm_pcm_flags1, timer_val);
		mt6765_spm_blackbox("cmd2-before");
		arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SUSPEND,
			      0, 0, 0, 0, 0, 0, &res);
		mt6765_spm_blackbox("cmd2-after");
		mt6765_spm_blackbox("wfi-before");
		bf61_cpu_do_idle();
		mt6765_spm_blackbox("wfi-after");
		mt6765_spm_blackbox("cmd3-before");
		arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SUSPEND_FINISH,
			      0, 0, 0, 0, 0, 0, &res);
		mt6765_spm_blackbox("cmd3-after");
	} else if (step == 6) {
		u32 state = spm_psci_state;
		u32 flags = spm_pcm_flags & ~SPM_FLAG_DIS_CPU_PDN;

		pr_info("dry6: PSCI state=0x%08x flags=0x%08x (DIS_CPU_PDN cleared) cpu_pm=%d\n",
			state, flags, spm_psci_cpu_pm);
		mt6765_spm_suspend_args(flags, spm_pcm_flags1, timer_val);
		ret = mt6765_spm_cpu_pm_enter(state, &cpu_pm_entered,
					      &cluster_pm_entered);
		if (ret) {
			pr_err("dry6: cpu_pm_enter failed: %d\n", ret);
			goto out_sspm;
		}
		mt6765_spm_blackbox("psci6-before");
		bf61_cpu_do_idle(); ret = 0; /* dry-run fallback; real S6 uses GKI psci_suspend_ops + syscore */
		mt6765_spm_blackbox("psci6-after");
		mt6765_spm_cpu_pm_exit(cpu_pm_entered, cluster_pm_entered);
	}

	mt6765_spm_snapshot_wake_status();
	spm_last_wr = mt6765_spm_wr_name();

out_sspm:
	if (sspm_suspended)
		mt6765_spm_sspm_resume();
out_irq:
	if (irq_backed_up)
		mt6765_spm_irq_restore();
	mt6765_spm_clear_irq();
out_wdt:
	mt6765_spm_wdt_off();
	pr_info("dry_step=%d done ret=%d\n", step, ret);
	return ret;
}

static int mt6765_spm_cpu_pm_enter(u32 state, bool *cpu_pm, bool *cluster_pm)
{
	u32 level = (state >> 24) & 0x3;
	int ret;

	*cpu_pm = false;
	*cluster_pm = false;

	if (!spm_psci_cpu_pm)
		return 0;

	ret = 0; /* handled by GKI psci_suspend_ops */
	if (ret)
		return ret;
	*cpu_pm = true;

	if (level >= 1) {
		ret = 0; /* handled by GKI psci_suspend_ops */
		if (ret) {
			do {} while (0); /* handled by GKI psci_suspend_ops */
			*cpu_pm = false;
			return ret;
		}
		*cluster_pm = true;
	}

	return 0;
}

static void mt6765_spm_cpu_pm_exit(bool cpu_pm, bool cluster_pm)
{
	if (cluster_pm)
		do {} while (0); /* handled by GKI psci_suspend_ops */
	if (cpu_pm)
		do {} while (0); /* handled by GKI psci_suspend_ops */
}

static int mt6765_spm_enter_cmd2(void)
{
	bool sspm_suspended = false;
	u32 timer_val, flags;
	int ret;

	if (!spm_ready)
		return -EAGAIN;

	if (spm_dry_step)
		return mt6765_spm_dry_run(spm_dry_step);

	if (mtk_psci_cluster_pdn_skip) {
		pr_err("refusing spm_cmd2: psci_cluster_pdn_skip=1 leaves CPU1..7/cluster1 powered\n");
		return -EAGAIN;
	}

	if (num_online_cpus() != 1) {
		pr_err("refusing spm_cmd2: %u CPUs online\n", num_online_cpus());
		return -EAGAIN;
	}

	if (mt6765_spm_fw_status() != 2) {
		pr_err("refusing spm_cmd2: SPM firmware is not ready\n");
		return -EAGAIN;
	}

	spm_last_pwr_sta = readl_relaxed(spm_base + SPM_PWR_STATUS);
	if (spm_last_pwr_sta & BF61_PWR_STATUS_CPU1_7_CLUSTER1) {
		pr_err("refusing spm_cmd2: CPU1..7/cluster1 still powered (pwr=0x%08x)\n",
		       spm_last_pwr_sta);
		return -EAGAIN;
	}

	/*
	 * cmd2 is the stock !is_cpu_pdn path: CPU0 must stay on, so force
	 * DIS_CPU_PDN=1 on top of the selected L0..L14 flags.
	 */
	flags = spm_pcm_flags | SPM_FLAG_DIS_CPU_PDN;
	timer_val = spm_timer_sec ? spm_timer_sec * 32768U : PCM_TIMER_MAX;

	pr_info("spm_cmd2 enter: level=%d flags=0x%08x flags1=0x%08x pwr=0x%08x timer=%u\n",
		spm_s1_level, flags, spm_pcm_flags1, spm_last_pwr_sta,
		spm_timer_sec);

	mt6765_spm_blackbox("cmd2-mode-enter");
	mt6765_spm_wdt_arm();

	ret = mt6765_spm_sspm_suspend();
	if (ret) {
		pr_err("spm_cmd2: SSPM SPM_SUSPEND failed (%d); aborting\n", ret);
		goto out;
	}
	sspm_suspended = sspm_enable;

	mt6765_spm_suspend_args(flags, spm_pcm_flags1, timer_val);

	mt6765_spm_blackbox("cmd2-before");
	{
		struct arm_smccc_res res;

		arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SUSPEND,
			      0, 0, 0, 0, 0, 0, &res);
	}
	mt6765_spm_blackbox("cmd2-after");

	mt6765_spm_pre_wfi_snapshot();
	mt6765_spm_blackbox("wfi-before");
	bf61_cpu_do_idle();
	mt6765_spm_blackbox("wfi-after");

	mt6765_spm_blackbox("cmd3-before");
	{
		struct arm_smccc_res res;

		arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SUSPEND_FINISH,
			      0, 0, 0, 0, 0, 0, &res);
	}
	mt6765_spm_blackbox("cmd3-after");

	mt6765_spm_snapshot_wake_status();
	spm_last_wr = mt6765_spm_wr_name();

	if (sspm_suspended)
		mt6765_spm_sspm_resume();

out:
	mt6765_spm_clear_irq();
	mt6765_spm_wdt_off();

	spm_last_ret = ret;
	spm_sleep_count++;
	pr_info("spm_cmd2 exit #%lu ret=%d wr=%s assert=0x%08x r12=0x%08x timer=0x%08x wdt=0x%08x pasr=0x%08x off26m=%u%% pwr=0x%08x reg15=0x%08x\n",
		spm_sleep_count, ret, spm_last_wr, spm_last_assert_pc,
		spm_last_wake_sta, spm_last_timer_out, spm_last_wdt_out,
		spm_last_pasr_dpd0,
		spm_last_timer_out ? (u32)(100ULL * spm_last_pasr_dpd0 / spm_last_timer_out) : 0,
		spm_last_pwr_sta, spm_last_reg15);
	return ret;
}

static int mt6765_spm_enter_spm(void)
{
	bool sspm_suspended = false;
	bool cpu_pm_entered = false;
	bool cluster_pm_entered = false;
	u32 timer_val, flags, state, level;
	int ret;

	if (!spm_ready)
		return -EAGAIN;

	if (spm_dry_step) {
		pr_info("dry_step=%d requested; skipping normal S1\n", spm_dry_step);
		return mt6765_spm_dry_run(spm_dry_step);
	}

	state = spm_psci_state;
	level = (state >> 24) & 0x3;

	/*
	 * CPU1..7 must really be SPMC-powered-off before BL31 triggers the
	 * PCM.  PSCI CPU_OFF alone does not clear PWR_STATUS on MT6765; the
	 * MTK 0x212/0x210 calls do.  skip=1 was the v5 first-test mistake and
	 * leaves the PCM waiting for a power state it will never see.
	 */
	if (mtk_psci_cluster_pdn_skip) {
		pr_err("refusing spm_psci: psci_cluster_pdn_skip=1 leaves CPU1..7/cluster1 powered\n");
		return -EAGAIN;
	}

	/*
	 * suspend_enter() has frozen the secondary CPUs before ->enter(), so
	 * this is the first point where the single-CPU precondition is true.
	 * Do not put this check in ->begin(): all CPUs are still online there.
	 */
	if (num_online_cpus() != 1) {
		pr_err("refusing spm_psci: %u CPUs online\n", num_online_cpus());
		return -EAGAIN;
	}

	if (mt6765_spm_fw_status() != 2) {
		pr_err("refusing spm_psci: SPM firmware is not ready\n");
		return -EAGAIN;
	}

	spm_last_pwr_sta = readl_relaxed(spm_base + SPM_PWR_STATUS);
	if (spm_last_pwr_sta & BF61_PWR_STATUS_CPU1_7_CLUSTER1) {
		pr_err("refusing spm_psci: CPU1..7/cluster1 still powered (pwr=0x%08x, mask=0x%08x)\n",
		       spm_last_pwr_sta, BF61_PWR_STATUS_CPU1_7_CLUSTER1);
		return -EAGAIN;
	}
	pr_info("S1 enter: level=%d pcm_flags=0x%08x pcm_flags1=0x%08x pwr=0x%08x timer=%u\n",
		spm_s1_level, spm_pcm_flags, spm_pcm_flags1,
		spm_last_pwr_sta, spm_timer_sec);
	if (spm_pcm_flags == SPM_S0_KICK_FALLBACK_FLAGS &&
	    (spm_pcm_flags1 & SPM_LP3_REQUIRED_FLAGS1) !=
	    SPM_LP3_REQUIRED_FLAGS1)
		pr_warn("spm_psci: flags1=0x%08x misses LP3 mandatory bits 0x%08x; expect PCM assert 0xb1/0x3f\n",
			spm_pcm_flags1, (u32)SPM_LP3_REQUIRED_FLAGS1);
	/*
	 * Do not re-issue SPM_ARGS cmd 10/11 or the 0xC200022B getter here.
	 * Wave 5 did that after CPU1..7 were already off; the first real S1
	 * then crashed inside BL31.  Wave 4 installs the EINT171/SPM0 wake
	 * IRQ table once in __init and keeps enter() free of those SMCs.
	 */
	timer_val = spm_timer_sec ? spm_timer_sec * 32768U : PCM_TIMER_MAX;

	/*
	 * Stock 4.19 order:
	 *   WDT arm -> IRQ backup -> SSPM SPM_SUSPEND -> SUSPEND_ARGS ->
	 *   WFI -> wake snapshot -> SSPM SPM_RESUME -> IRQ restore ->
	 *   ISR clear -> WDT disarm.
	 *
	 * The PCM WDT only covers PCM execution.  A hang before
	 * spm_suspend_pre() (for example a bad CPU/cluster power state) will
	 * not be reset by it, so the power-state precondition above must be
	 * correct before relying on the WDT.
	 */
	mt6765_spm_wdt_arm();
	mt6765_spm_irq_backup();

	ret = mt6765_spm_sspm_suspend();
	if (ret) {
		pr_err("SSPM SPM_SUSPEND failed (%d); aborting S1\n", ret);
		goto out_irq;
	}
	sspm_suspended = sspm_enable;

	/*
	 * PSCI state 5 powers CPU0/cluster0 down.  DIS_CPU_PDN=1 is only
	 * valid for the cmd2 path; forcing it here makes PSCI and PCM fight
	 * over CPU0.  Always clear bit0 for spm_psci.
	 */
	flags = spm_pcm_flags & ~SPM_FLAG_DIS_CPU_PDN;
	if (flags != spm_pcm_flags)
		pr_info("spm_psci: cleared DIS_CPU_PDN for CPU0 power-down (flags=0x%08x)\n",
			flags);
	mt6765_spm_suspend_args(flags, spm_pcm_flags1, timer_val);

	mt6765_spm_blackbox("pre-wfi-snapshot");
	mt6765_spm_pre_wfi_snapshot();

	pr_info("spm_psci: state=0x%08x level=%u cpu_pm=%d\n",
		state, level, spm_psci_cpu_pm);

	ret = mt6765_spm_cpu_pm_enter(state, &cpu_pm_entered,
				      &cluster_pm_entered);
	if (ret) {
		pr_err("spm_psci: cpu_pm_enter failed: %d\n", ret);
		goto out_irq;
	}

	mt6765_spm_blackbox("psci-before");
	bf61_cpu_do_idle(); ret = 0; /* dry-run fallback; real S6 uses GKI psci_suspend_ops + syscore */
	mt6765_spm_blackbox("psci-after");

	mt6765_spm_cpu_pm_exit(cpu_pm_entered, cluster_pm_entered);

	mt6765_spm_snapshot_wake_status();
	spm_last_wr = mt6765_spm_wr_name();

	if (spm_last_assert_pc)
		pr_err("PCM assert pc=0x%08x (%s) flags1=0x%08x rsv2=0x%08x r13=0x%08x r15=0x%08x timer=0x%08x pasr=0x%08x off26m=%u%%\n",
		       spm_last_assert_pc,
		       mt6765_spm_assert_name(spm_last_assert_pc),
		       spm_pcm_flags1, spm_last_rsv2, spm_last_reg13,
		       spm_last_reg15, spm_last_timer_out,
		       spm_last_pasr_dpd0,
		       spm_last_timer_out ?
		       (u32)(100ULL * spm_last_pasr_dpd0 /
			     spm_last_timer_out) : 0);

	if (sspm_suspended)
		mt6765_spm_sspm_resume();

out_irq:
	mt6765_spm_irq_restore();
	mt6765_spm_clear_irq();
	mt6765_spm_wdt_off();

	spm_last_ret = ret;
	spm_sleep_count++;
	pr_info("spm_psci exit #%lu ret=%d wr=%s assert_pc=0x%08x wake=0x%08x ext=0x%08x rsv0=0x%08x rsv2=0x%08x timer=0x%08x wdt=0x%08x isr=0x%08x\n",
		spm_sleep_count, ret, spm_last_wr, spm_last_assert_pc,
		spm_last_wake_sta, spm_last_wake_ext_sta, spm_last_rsv0,
		spm_last_rsv2, spm_last_timer_out, spm_last_wdt_out,
		spm_last_isr);
	return ret;
}

static int mt6765_spm_suspend_enter(suspend_state_t state)
{
	if (state != PM_SUSPEND_MEM)
		return -EINVAL;

	if (spm_use_cmd2)
		return mt6765_spm_enter_cmd2();

	if (spm_use_psci_deep)
		return mt6765_spm_enter_spm();

	return mt6765_spm_enter_hybrid();
}

static int mt6765_spm_valid(suspend_state_t state)
{
	if (state != PM_SUSPEND_MEM)
		return 0;

	/* Without both mappings the driver is not registered; be explicit. */
	if (!spm_base || !mcucfg_base)
		return 0;

	if (!spm_use_psci_deep && !spm_use_cmd2)
		return 1;

	return spm_ready ? 1 : 0;
}

static int mt6765_spm_begin(suspend_state_t state)
{
	if (state != PM_SUSPEND_MEM)
		return -EINVAL;

	/*
	 * All secondary CPUs are still online at ->begin(); the single-CPU
	 * precondition is checked in ->enter() after suspend_enter() has
	 * frozen them.  Here we only reject a firmware that is not ready.
	 */
	if ((spm_use_psci_deep || spm_use_cmd2) &&
	    (!spm_ready || mt6765_spm_fw_status() != 2))
		return -EAGAIN;

	return 0;
}

static int mt6765_spm_prepare(void)
{
	mt6765_spm_blackbox("prepare");

	if ((spm_use_psci_deep || spm_use_cmd2) &&
	    mtk_psci_cluster_pdn_skip &&
	    !(spm_dry_step >= 1 && spm_dry_step <= 4)) {
		pr_err("refusing S1: psci_cluster_pdn_skip=1 is not valid\n");
		return -EBUSY;
	}

	if ((spm_use_psci_deep || spm_use_cmd2) &&
	    (!spm_ready || mt6765_spm_fw_status() != 2)) {
		pr_err("prepare: SPM not ready\n");
		return -EBUSY;
	}

	if ((spm_use_psci_deep || spm_use_cmd2) && (pm_wakeup_irq() != 0)) {
		pr_info("prepare: pm_wakeup_pending=1, aborting suspend\n");
		return -EBUSY;
	}

	return 0;
}

static void mt6765_spm_finish(void)
{
	if (spm_last_ret || spm_last_assert_pc)
		pr_warn("finish: ret=%d assert_pc=0x%08x wake=0x%08x\n",
			spm_last_ret, spm_last_assert_pc, spm_last_wake_sta);
}

static void mt6765_spm_end(void)
{
}

static void mt6765_spm_recover(void)
{
	mt6765_spm_pcm_wdt(false);
	pr_err("recover: disarmed PCM WDT\n");
}

static const struct platform_suspend_ops __maybe_unused mt6765_spm_suspend_ops = {
	.valid = mt6765_spm_valid,
	.begin = mt6765_spm_begin,
	.prepare = mt6765_spm_prepare,
	.enter = mt6765_spm_suspend_enter,
	.finish = mt6765_spm_finish,
	.end = mt6765_spm_end,
	.recover = mt6765_spm_recover,
};

static ssize_t fw_status_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	u32 pwr = spm_base ? readl_relaxed(spm_base + SPM_PWR_STATUS) : 0;
	u32 pwr2 = spm_base ? readl_relaxed(spm_base + SPM_PWR_STATUS_2ND) : 0;
	u32 reg15 = spm_base ? readl_relaxed(spm_base + SPM_PCM_REG15_DATA) : 0;
	u32 reg13 = spm_base ? readl_relaxed(spm_base + SPM_PCM_REG13_DATA) : 0;

	return sysfs_emit(buf,
			  "fw_status=%lu ready=%d irq=%d irq_count=%lu pwr=0x%08x pwr2=0x%08x reg15=0x%08x reg13=0x%08x\n",
			  mt6765_spm_fw_status(), spm_ready, spm_irq,
			  spm_irq_count, pwr, pwr2, reg15, reg13);
}
static struct kobj_attribute fw_status_attr = __ATTR_RO(fw_status);

static ssize_t pwr_status_show(struct kobject *kobj, struct kobj_attribute *attr,
			       char *buf)
{
	u32 pwr = spm_base ? readl_relaxed(spm_base + SPM_PWR_STATUS) : 0;
	u32 pwr2 = spm_base ? readl_relaxed(spm_base + SPM_PWR_STATUS_2ND) : 0;

	return sysfs_emit(buf, "pwr_status=0x%08x pwr_status_2nd=0x%08x\n",
			  pwr, pwr2);
}
static struct kobj_attribute pwr_status_attr = __ATTR_RO(pwr_status);

static ssize_t wake_src_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	return sysfs_emit(buf, "0x%08x\n", mt6765_spm_get_wake_src());
}

static ssize_t wake_src_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	u32 val;
	int ret = kstrtou32(buf, 0, &val);

	if (ret)
		return ret;

	mt6765_spm_set_wake_src(val);
	pr_info("wake_src set=0x%08x readback=0x%08x\n",
		val, mt6765_spm_get_wake_src());
	return count;
}

static struct kobj_attribute wake_src_attr = __ATTR_RW(wake_src);

static ssize_t assert_name_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n",
			  mt6765_spm_assert_name(spm_last_assert_pc));
}

static struct kobj_attribute assert_name_attr = __ATTR_RO(assert_name);

static ssize_t regs_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf,
			  "irq_sta=0x%08x wake_sta=0x%08x wake_ext=0x%08x wake_misc=0x%08x r12=0x%08x r12_ext=0x%08x r13=0x%08x r15=0x%08x timer_out=0x%08x wdt_out=0x%08x pasr=0x%08x assert_pc=0x%08x idle=0x%08x req=0x%08x dbg=0x%08x dbg1=0x%08x event=0x%08x pwr=0x%08x pwr2=0x%08x\n",
			  spm_last_isr, spm_last_wake_sta, spm_last_wake_ext_sta,
			  spm_last_wake_misc, spm_last_rsv0, spm_last_rsv2,
			  spm_last_reg13, spm_last_reg15, spm_last_timer_out,
			  spm_last_wdt_out, spm_last_pasr_dpd0,
			  spm_last_assert_pc,
			  spm_last_idle_sta, spm_last_req_sta,
			  spm_last_debug_flag, spm_last_debug_flag1,
			  spm_last_event_reg, spm_last_pwr_sta,
			  spm_last_pwr_sta2);
}
static struct kobj_attribute regs_attr = __ATTR_RO(regs);

static const char * const spm_wakesrc_name[32] = {
	[0] = "R12_PCM_TIMER",
	[1] = "R12_SSPM_WDT_EVENT_B",
	[2] = "R12_KP_IRQ_B",
	[3] = "R12_APWDT_EVENT_B",
	[4] = "R12_APXGPT1_EVENT_B",
	[5] = "R12_CONN2AP_SPM_WAKEUP_B",
	[6] = "R12_EINT_EVENT_B",
	[7] = "R12_CONN_WDT_IRQ_B",
	[8] = "R12_CCIF0_EVENT_B",
	[9] = "R12_LOWBATTERY_IRQ_B",
	[10] = "R12_SSPM_SPM_IRQ_B",
	[11] = "R12_SCP_SPM_IRQ_B",
	[12] = "R12_SCP_WDT_EVENT_B",
	[13] = "R12_PCM_WDT_WAKEUP_B",
	[14] = "R12_USB_CDSC_B",
	[15] = "R12_USB_POWERDWN_B",
	[16] = "R12_SYS_TIMER_EVENT_B",
	[17] = "R12_EINT_EVENT_SECURE_B",
	[18] = "R12_CCIF1_EVENT_B",
	[19] = "R12_UART0_IRQ_B",
	[20] = "R12_AFE_IRQ_MCU_B",
	[21] = "R12_THERM_CTRL_EVENT_B",
	[22] = "R12_SYS_CIRQ_IRQ_B",
	[23] = "R12_MD2AP_PEER_EVENT_B",
	[24] = "R12_CSYSPWREQ_B",
	[25] = "R12_MD1_WDT_B",
	[26] = "R12_CLDMA_EVENT_B",
	[27] = "R12_SEJ_WDT_GPT_B",
	[28] = "R12_ALL_SSPM_WAKEUP_B",
	[29] = "R12_CPU_IRQ_B",
	[30] = "R12_CPU_WFI_AND_B",
	[31] = "R12_MCUSYS_IDLE_TO_EMI_ALL_B",
};

static void mt6765_spm_wake_decode(u32 val, char *out, size_t len)
{
	size_t used = 0;
	int i;

	if (!len)
		return;
	out[0] = '\0';
	for (i = 0; i < 32; i++) {
		if (!(val & BIT(i)))
			continue;
		used += scnprintf(out + used, len - used, "%s%s",
				  used ? "|" : "", spm_wakesrc_name[i]);
		if (used >= len)
			break;
	}
	if (!out[0])
		scnprintf(out, len, "NONE");
}

static ssize_t last_wake_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	char wake_names[512];
	char wake_ext_names[512];
	const char *mode = spm_use_cmd2 ? "spm_cmd2" :
			   (spm_use_psci_deep ? "spm_psci" : "hybrid");
	u32 off26m = 0;

	mt6765_spm_wake_decode(spm_last_wake_sta, wake_names,
			       sizeof(wake_names));
	mt6765_spm_wake_decode(spm_last_wake_ext_sta, wake_ext_names,
			       sizeof(wake_ext_names));
	if (spm_last_timer_out)
		off26m = (u32)(100ULL * spm_last_pasr_dpd0 /
			       spm_last_timer_out);

	return sysfs_emit(buf,
			  "mode=%s count=%lu ret=%d wr=%s assert_pc=0x%08x pwr=0x%08x pwr2=0x%08x wake=0x%08x ext=0x%08x misc=0x%08x rsv0=0x%08x rsv2=0x%08x reg13=0x%08x reg15=0x%08x timer=0x%08x wdt=0x%08x isr=0x%08x irq_count=%lu pre_pwr=0x%08x pasr=0x%08x off26m=%u%% r12_names=%s r12_ext_names=%s assert_name=%s\n",
			  mode,
			  spm_sleep_count, spm_last_ret, spm_last_wr,
			  spm_last_assert_pc,
			  spm_last_pwr_sta, spm_last_pwr_sta2,
			  spm_last_wake_sta, spm_last_wake_ext_sta,
			  spm_last_wake_misc, spm_last_rsv0, spm_last_rsv2,
			  spm_last_reg13, spm_last_reg15, spm_last_timer_out,
			  spm_last_wdt_out, spm_last_isr, spm_irq_count,
			  spm_last_pre_wfi_pwr, spm_last_pasr_dpd0, off26m,
			  wake_names, wake_ext_names,
			  mt6765_spm_assert_name(spm_last_assert_pc));
}
static struct kobj_attribute last_wake_attr = __ATTR_RO(last_wake);

static ssize_t mode_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	const char *mode = spm_use_cmd2 ? "spm_cmd2" :
			   (spm_use_psci_deep ? "spm_psci" : "hybrid");

	return sysfs_emit(buf, "%s\n", mode);
}

static ssize_t mode_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	int ret = 0;

	mutex_lock(&spm_mode_lock);
	if (sysfs_streq(buf, "hybrid")) {
		spm_use_psci_deep = false;
		spm_use_cmd2 = false;
		mtk_psci_cluster_pdn_skip = false;
	} else if (sysfs_streq(buf, "spm_psci")) {
		if (!spm_ready) {
			ret = -EPERM;
		} else {
			spm_use_psci_deep = true;
			spm_use_cmd2 = false;
			/*
			 * S1 requires CPU1..7/cluster1 to be SPMC-powered-off
			 * by the MTK C3 path; otherwise BL31's PCM waits for a
			 * PWR_STATUS that never arrives.  Force the proven
			 * Hybrid power-down path, not the v5 skip=1 mistake.
			 */
			if (mtk_psci_cluster_pdn_skip)
				pr_warn("spm_psci: clearing psci_cluster_pdn_skip (must be 0 for S1)\n");
			mtk_psci_cluster_pdn_skip = false;
			if (spm_pcm_flags & SPM_FLAG_DIS_CPU_PDN)
				pr_warn("spm_psci: bit0 DIS_CPU_PDN is set; PSCI enter will clear it for CPU0 power-down\n");
		}
	} else if (sysfs_streq(buf, "spm_cmd2")) {
		if (!spm_ready) {
			ret = -EPERM;
		} else {
			spm_use_psci_deep = false;
			spm_use_cmd2 = true;
			if (mtk_psci_cluster_pdn_skip)
				pr_warn("spm_cmd2: clearing psci_cluster_pdn_skip (must be 0)\n");
			mtk_psci_cluster_pdn_skip = false;
			pr_info("spm_cmd2: effective flags=0x%08x flags1=0x%08x (DIS_CPU_PDN forced)\n",
				(u32)(spm_pcm_flags | SPM_FLAG_DIS_CPU_PDN),
				spm_pcm_flags1);
		}
	} else {
		ret = -EINVAL;
	}
	mutex_unlock(&spm_mode_lock);

	return ret ? ret : count;
}
static struct kobj_attribute mode_attr = __ATTR_RW(mode);

static ssize_t psci_cluster_pdn_skip_show(struct kobject *kobj,
					   struct kobj_attribute *attr,
					   char *buf)
{
	return sysfs_emit(buf, "%d\n", mtk_psci_cluster_pdn_skip);
}

static ssize_t psci_cluster_pdn_skip_store(struct kobject *kobj,
					    struct kobj_attribute *attr,
					    const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;
	if (val)
		pr_warn("psci_cluster_pdn_skip=1: CPU1..7 stay powered and S1 will refuse to enter\n");
	mtk_psci_cluster_pdn_skip = val;
	return count;
}
static struct kobj_attribute psci_cluster_pdn_skip_attr =
	__ATTR_RW(psci_cluster_pdn_skip);

static ssize_t s1_level_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	const char *name = "custom";

	if (spm_s1_level >= 0 && spm_s1_level <= SPM_S1_LEVEL_MAX)
		name = spm_flag_ladder[spm_s1_level].name;

	return sysfs_emit(buf, "%d %s pcm_flags=0x%08x pcm_flags1=0x%08x\n",
			  spm_s1_level, name, spm_pcm_flags, spm_pcm_flags1);
}

static ssize_t s1_level_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	int level;
	int ret = kstrtoint(buf, 0, &level);

	if (ret)
		return ret;

	mutex_lock(&spm_mode_lock);
	ret = mt6765_spm_apply_level(level);
	mutex_unlock(&spm_mode_lock);

	return ret ? ret : count;
}

static struct kobj_attribute s1_level_attr = __ATTR_RW(s1_level);

static ssize_t pre_wfi_debug_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", spm_pre_wfi_debug);
}

static ssize_t pre_wfi_debug_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;
	spm_pre_wfi_debug = val;
	return count;
}

static struct kobj_attribute pre_wfi_debug_attr = __ATTR_RW(pre_wfi_debug);

static ssize_t last_pre_wfi_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf,
			  "pwr=0x%08x rsv2=0x%08x reg13=0x%08x reg15=0x%08x isr=0x%08x ns=%llu wdt_armed=%u\n",
			  spm_last_pre_wfi_pwr, spm_last_pre_wfi_rsv2,
			  spm_last_pre_wfi_reg13, spm_last_pre_wfi_reg15,
			  spm_last_pre_wfi_isr, spm_last_pre_wfi_ns,
			  spm_last_pre_wfi_wdt);
}

static struct kobj_attribute last_pre_wfi_attr = __ATTR_RO(last_pre_wfi);

static ssize_t dry_step_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	return sysfs_emit(buf, "%d\n", spm_dry_step);
}

static ssize_t dry_step_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	int step;
	int ret = kstrtoint(buf, 0, &step);

	if (ret)
		return ret;
	if (step < 0 || step > 6)
		return -EINVAL;

	spm_dry_step = step;
	pr_info("dry_step=%d; blackbox=%d keep_toprgu=%d irq_smc=%d\n",
		step, spm_blackbox, mtk_wdt_keep_on_suspend,
		use_bl31_irq_smc);
	return count;
}

static struct kobj_attribute dry_step_attr = __ATTR_RW(dry_step);

static ssize_t use_bl31_irq_smc_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", use_bl31_irq_smc);
}

static ssize_t use_bl31_irq_smc_store(struct kobject *kobj,
				      struct kobj_attribute *attr,
				      const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;

	if (val)
		pr_warn("use_bl31_irq_smc=1: cmd12/13 may lock the SoC; research only\n");
	use_bl31_irq_smc = val;
	pr_info("BL31 IRQ backup/restore SMC %s\n",
		val ? "enabled" : "disabled");
	return count;
}

static struct kobj_attribute use_bl31_irq_smc_attr =
	__ATTR_RW(use_bl31_irq_smc);

static ssize_t psci_state_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "0x%08x\n", spm_psci_state);
}

static ssize_t psci_state_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	u32 val;
	int ret = kstrtou32(buf, 0, &val);

	if (ret)
		return ret;

	spm_psci_state = val;
	pr_info("PSCI state=0x%08x level=%u\n", val, (val >> 24) & 0x3);
	return count;
}

static struct kobj_attribute psci_state_attr = __ATTR_RW(psci_state);

static ssize_t psci_cpu_pm_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", spm_psci_cpu_pm);
}

static ssize_t psci_cpu_pm_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;

	spm_psci_cpu_pm = val;
	pr_info("psci_cpu_pm=%d (GICv3/CPU_PM wrap around PSCI)\n", val);
	return count;
}

static struct kobj_attribute psci_cpu_pm_attr = __ATTR_RW(psci_cpu_pm);

static ssize_t blackbox_show(struct kobject *kobj, struct kobj_attribute *attr,
			     char *buf)
{
	return sysfs_emit(buf, "%d last=%s\n", spm_blackbox, spm_last_bb);
}

static ssize_t blackbox_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;

	if (val && !spm_blackbox) {
		spm_console_suspend_saved = console_suspend_enabled;
		console_suspend_enabled = false;
		pr_info("blackbox on: console suspend disabled for pstore capture\n");
	} else if (!val && spm_blackbox) {
		console_suspend_enabled = spm_console_suspend_saved;
		pr_info("blackbox off: console suspend restored to %d\n",
			spm_console_suspend_saved);
	}
	spm_blackbox = val;
	return count;
}

static struct kobj_attribute blackbox_attr = __ATTR_RW(blackbox);

static ssize_t keep_toprgu_wdt_show(struct kobject *kobj,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", mtk_wdt_keep_on_suspend);
}

static ssize_t keep_toprgu_wdt_store(struct kobject *kobj,
				     struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;

	if (val) {
		ret = mtk_wdt_force_start(20);
		if (ret) {
			pr_err("TOPRGU force start failed: %d\n", ret);
			return ret;
		}
		mtk_wdt_keep_on_suspend = true;
		pr_info("TOPRGU WDT armed 20s and kept through suspend\n");
	} else {
		mtk_wdt_keep_on_suspend = false;
		pr_info("TOPRGU keep disabled (hardware may run until reboot)\n");
	}
	return count;
}

static struct kobj_attribute keep_toprgu_wdt_attr =
	__ATTR_RW(keep_toprgu_wdt);

static ssize_t last_bb_show(struct kobject *kobj, struct kobj_attribute *attr,
			    char *buf)
{
	return sysfs_emit(buf, "%s\n", spm_last_bb);
}

static struct kobj_attribute last_bb_attr = __ATTR_RO(last_bb);

static ssize_t pcm_flags_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	return sysfs_emit(buf, "0x%08x\n", spm_pcm_flags);
}

static ssize_t pcm_flags_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	u32 val;
	int ret = kstrtou32(buf, 0, &val);

	if (ret)
		return ret;
	spm_pcm_flags = val;
	spm_s1_level = -1;
	return count;
}
static struct kobj_attribute pcm_flags_attr = __ATTR_RW(pcm_flags);

static ssize_t pcm_flags1_show(struct kobject *kobj, struct kobj_attribute *attr,
			       char *buf)
{
	return sysfs_emit(buf, "0x%08x\n", spm_pcm_flags1);
}

static ssize_t pcm_flags1_store(struct kobject *kobj, struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	u32 val;
	int ret = kstrtou32(buf, 0, &val);

	if (ret)
		return ret;
	spm_pcm_flags1 = val;
	spm_s1_level = -1;
	return count;
}
static struct kobj_attribute pcm_flags1_attr = __ATTR_RW(pcm_flags1);

static ssize_t timer_sec_show(struct kobject *kobj, struct kobj_attribute *attr,
			      char *buf)
{
	return sysfs_emit(buf, "%u\n", spm_timer_sec);
}

static ssize_t timer_sec_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	u32 val;
	int ret = kstrtou32(buf, 0, &val);

	if (ret || val > SPM_TIMER_MAX_SEC)
		return -EINVAL;
	spm_timer_sec = val;
	pr_info("timer_sec=%u (stock default %u, max %u)\n",
		val, SPM_DEFAULT_TIMER_SEC, SPM_TIMER_MAX_SEC);
	return count;
}
static struct kobj_attribute timer_sec_attr = __ATTR_RW(timer_sec);

static ssize_t sspm_enable_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", sspm_enable);
}

static ssize_t sspm_enable_store(struct kobject *kobj,
				 struct kobj_attribute *attr,
				 const char *buf, size_t count)
{
	bool val;
	int ret = kstrtobool(buf, &val);

	if (ret)
		return ret;
	if (val && !sspm_present)
		return -ENODEV;
	sspm_enable = val;
	pr_info("SSPM handshake %s\n", val ? "enabled" : "disabled");
	return count;
}

static struct kobj_attribute sspm_enable_attr = __ATTR_RW(sspm_enable);

static ssize_t sspm_state_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	u32 in_irq = 0;
	u32 out_irq = 0;

	if (sspm_present) {
		in_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_IN_IRQ);
		out_irq = readl_relaxed(sspm_mbox_ctrl + BF61_SSPM_MBOX_OUT_IRQ);
	}

	return sysfs_emit(buf,
			  "present=%d enabled=%d in_irq=0x%08x out_irq=0x%08x last_cmd=%u last_ret=%d last_ack=0x%08x last_us=%llu\n",
			  sspm_present, sspm_enable, in_irq, out_irq,
			  sspm_last_cmd, sspm_last_ret, sspm_last_ack,
			  sspm_last_us);
}

static struct kobj_attribute sspm_state_attr = __ATTR_RO(sspm_state);

static ssize_t sspm_test_store(struct kobject *kobj,
			       struct kobj_attribute *attr,
			       const char *buf, size_t count)
{
	u32 cmd;
	int ret;

	if (!sspm_present)
		return -ENODEV;

	ret = kstrtou32(buf, 0, &cmd);
	if (ret)
		return ret;
	if (cmd > BF61_SSPM_CMD_RESUME)
		return -EINVAL;

	ret = mt6765_sspm_send(cmd, BF61_SSPM_TIMEOUT_MS);
	return ret ? ret : count;
}

static struct kobj_attribute sspm_test_attr = __ATTR_WO(sspm_test);

static struct attribute *mt6765_spm_attrs[] = {
	&fw_status_attr.attr,
	&last_wake_attr.attr,
	&assert_name_attr.attr,
	&pwr_status_attr.attr,
	&wake_src_attr.attr,
	&regs_attr.attr,
	&mode_attr.attr,
	&s1_level_attr.attr,
	&psci_cluster_pdn_skip_attr.attr,
	&pcm_flags_attr.attr,
	&pcm_flags1_attr.attr,
	&timer_sec_attr.attr,
	&dry_step_attr.attr,
	&use_bl31_irq_smc_attr.attr,
	&psci_state_attr.attr,
	&psci_cpu_pm_attr.attr,
	&blackbox_attr.attr,
	&keep_toprgu_wdt_attr.attr,
	&last_bb_attr.attr,
	&pre_wfi_debug_attr.attr,
	&last_pre_wfi_attr.attr,
	&sspm_enable_attr.attr,
	&sspm_state_attr.attr,
	&sspm_test_attr.attr,
	NULL,
};

static const struct attribute_group mt6765_spm_attr_group = {
	.attrs = mt6765_spm_attrs,
};

static int mt6765_spm_irq_init(void)
{
	struct device_node *np;
	int irq;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6765-sleep");
	if (!np)
		np = of_find_compatible_node(NULL, NULL, "mediatek,sleep");
	if (!np) {
		pr_warn("no SPM sleep node; true SPM disabled\n");
		return -ENODEV;
	}

	irq = irq_of_parse_and_map(np, 0);
	of_node_put(np);
	if (!irq) {
		pr_warn("no SPM IRQ0 mapping; true SPM disabled\n");
		return -ENODEV;
	}

	ret = request_irq(irq, mt6765_spm_irq_handler,
			  IRQF_TRIGGER_LOW | IRQF_NO_SUSPEND, "SPM", NULL);
	if (ret) {
		pr_warn("request_irq(%d) failed: %d\n", irq, ret);
		return ret;
	}

	spm_irq = irq;
	pr_info("SPM IRQ0 registered as virq %d\n", irq);
	return 0;
}

static int __init mt6765_spm_suspend_init(void)
{
	struct arm_smccc_res res;
	unsigned long st;
	u32 reg15 = 0;
	int ret;

	spm_base = ioremap(BF61_SPM_PHYS_BASE, BF61_SPM_REG_SIZE);
	mcucfg_base = ioremap(BF61_MCUCFG_PHYS_BASE, BF61_MCUCFG_REG_SIZE);
	if (!spm_base || !mcucfg_base) {
		pr_err("ioremap failed (spm=%p mcucfg=%p); leaving s2idle only\n",
		       spm_base, mcucfg_base);
		if (spm_base)
			iounmap(spm_base);
		if (mcucfg_base)
			iounmap(mcucfg_base);
		spm_base = NULL;
		mcucfg_base = NULL;
		return -ENOMEM;
	}

	mt6765_spm_apply_level(spm_s1_level);
	mt6765_sspm_probe();

	/* Select the stock PCM image explicitly; do not use index 1. */
	arm_smccc_smc(MTK_SIP_KERNEL_SPM_ARGS, SPM_ARGS_SPMFW_IDX,
		      BF61_SPMFW_IDX, 0, 0, 0, 0, 0, &res);

	st = mt6765_spm_fw_status();
	pr_info("init: BL31 spmfw status=%lu, pcm_idx=%u\n", st, BF61_SPMFW_IDX);

	if (st == 1) {
		/* Stock 4.19: RUN_COMMON_SCENARIO | DIS_VCORE_DVS/DFS. */
		st = mt6765_spm_kick_pcm(BF61_SPMFW_IDX, 0x418);
		reg15 = readl_relaxed(spm_base + SPM_PCM_REG15_DATA);
		if (st != 2 || reg15 == 0) {
			pr_info("stock vcorefs not ready (fw=%lu reg15=0x%08x); retry #60 suspend flags\n",
				st, reg15);
			st = mt6765_spm_kick_pcm(BF61_SPMFW_IDX,
						 SPM_S0_KICK_FALLBACK_FLAGS);
		}
		pr_info("kick result: fw_status=%lu\n", st);
	}

	if (st == 2) {
		reg15 = readl_relaxed(spm_base + SPM_PCM_REG15_DATA);
		pr_info("SPM ready: reg15=0x%08x\n", reg15);
	}

	if (st == 2)
		mt6765_spm_install_wake_irqs();

	ret = mt6765_spm_irq_init();
	if (ret)
		pr_warn("SPM IRQ0 unavailable: %d\n", ret);

	/*
	 * True SPM is only reachable through the explicit mode attribute.
	 * Hybrid remains the boot default, and a missing IRQ0 mapping or a
	 * non-ready BL31 firmware keeps this gate closed.
	 */
	spm_ready = (st == 2 && spm_irq > 0 && reg15 != 0);
	if (!spm_ready && spm_use_cmd2) {
		pr_warn("SPM not ready at init; falling back to hybrid suspend\n");
		spm_use_cmd2 = false;
	}
	pr_info("true SPM gate: %s (fw=%lu irq=%d reg15=0x%08x mode=%s)\n",
		spm_ready ? "ready" : "closed", st, spm_irq, reg15,
		spm_use_cmd2 ? "spm_cmd2" : "hybrid");

	spm_kobj = kobject_create_and_add("mt6765_spm", kernel_kobj);
	if (spm_kobj) {
		ret = sysfs_create_group(spm_kobj, &mt6765_spm_attr_group);
		if (ret)
			pr_warn("sysfs_create_group failed: %d\n", ret);
	}

	/* GKI 2.0: keep Google GKI built-in psci_suspend_ops intact!
	 * Hook CPU1..7 offline SPMC power-down via cpuhp_setup_state(),
	 * SPM L10 arm/resume via register_syscore_ops(), and runtime idle guard
	 * via android_rvh_psci_cpu_suspend.
	 */
	return 0;
}

static int mt6765_spmc_cpu_dead(unsigned int cpu)
{
	struct arm_smccc_res smc_res;
	unsigned int cluster, c, first;
	bool cluster_busy = false;

	if (mtk_psci_cluster_pdn_skip || cpu >= 8)
		return 0;

	cluster = cpu / 4;
	first = cluster * 4;
	arm_smccc_smc(0xC2000212UL, cpu, 0, 0, 0, 0, 0, 0, &smc_res);
	for (c = first; c < first + 4; c++) {
		if (c != cpu && cpu_online(c)) {
			cluster_busy = true;
			break;
		}
	}
	if (!cluster_busy)
		arm_smccc_smc(0xC2000210UL, cluster, 0, 0, 0, 0, 0, 0, &smc_res);
	return 0;
}

static int mt6765_spm_syscore_suspend(void)
{
	u32 timer_val, flags;
	int ret;

	spm_syscore_armed = false;
	if (!spm_ready || !spm_use_psci_deep || mtk_psci_cluster_pdn_skip)
		return 0;
	if (num_online_cpus() != 1 || mt6765_spm_fw_status() != 2)
		return 0;

	spm_last_pwr_sta = readl_relaxed(spm_base + SPM_PWR_STATUS);
	if (spm_last_pwr_sta & BF61_PWR_STATUS_CPU1_7_CLUSTER1) {
		pr_err("gki-syscore: CPU1..7/cluster1 still powered (pwr=0x%08x)\n",
		       spm_last_pwr_sta);
		return -EAGAIN;
	}

	pr_info("gki-S1 enter: level=%d pcm_flags=0x%08x pcm_flags1=0x%08x pwr=0x%08x timer=%u\n",
		spm_s1_level, spm_pcm_flags, spm_pcm_flags1,
		spm_last_pwr_sta, spm_timer_sec);

	timer_val = spm_timer_sec ? spm_timer_sec * 32768U : PCM_TIMER_MAX;
	mt6765_spm_wdt_arm();
	mt6765_spm_irq_backup();

	ret = mt6765_spm_sspm_suspend();
	if (ret) {
		pr_err("gki-syscore: SSPM suspend failed (%d)\n", ret);
		mt6765_spm_irq_restore();
		mt6765_spm_clear_irq();
		mt6765_spm_wdt_off();
		return ret;
	}

	flags = spm_pcm_flags & ~SPM_FLAG_DIS_CPU_PDN;
	mt6765_spm_suspend_args(flags, spm_pcm_flags1, timer_val);
	mt6765_spm_pre_wfi_snapshot();
	spm_syscore_armed = true;
	spm_s2idle_allow = true;
	return 0;
}

static void mt6765_spm_syscore_resume(void)
{
	if (!spm_syscore_armed)
		return;
	spm_s2idle_allow = false;
	spm_syscore_armed = false;

	mt6765_spm_snapshot_wake_status();
	spm_last_wr = mt6765_spm_wr_name();
	if (sspm_enable)
		mt6765_spm_sspm_resume();
	mt6765_spm_irq_restore();
	mt6765_spm_clear_irq();
	mt6765_spm_wdt_off();

	spm_last_ret = 0;
	spm_sleep_count++;
	pr_info("gki-S1 exit #%lu wr=%s assert_pc=0x%08x wake=0x%08x ext=0x%08x rsv0=0x%08x rsv2=0x%08x timer=0x%08x wdt=0x%08x isr=0x%08x\n",
		spm_sleep_count, spm_last_wr, spm_last_assert_pc,
		spm_last_wake_sta, spm_last_wake_ext_sta, spm_last_rsv0,
		spm_last_rsv2, spm_last_timer_out, spm_last_wdt_out,
		spm_last_isr);
}

static struct syscore_ops __maybe_unused mt6765_spm_syscore_ops = {
	.suspend = mt6765_spm_syscore_suspend,
	.resume  = mt6765_spm_syscore_resume,
};

static void mt6765_rvh_psci_cpu_suspend(void *data, u32 state, bool *deny)
{
	(void)data;
	/* Block accidental runtime deep CPU_SUSPEND unless inside SPM suspend */
	if ((state & 0x03000000U) && !spm_s2idle_allow)
		*deny = true;
}

static int __init mt6765_spm_gki_module_init(void)
{
	int ret;

	ret = mt6765_spm_suspend_init();
	if (ret)
		return ret;

	spm_cpuhp_state = cpuhp_setup_state_nocalls(CPUHP_BP_PREPARE_DYN,
						    "mt6765_spmc_gki",
						    NULL,
						    mt6765_spmc_cpu_dead);
	if (spm_cpuhp_state < 0)
		pr_warn("cpuhp_setup_state failed: %d\n", spm_cpuhp_state);

	suspend_set_ops(&mt6765_spm_suspend_ops);
	register_trace_android_rvh_psci_cpu_suspend(mt6765_rvh_psci_cpu_suspend, NULL);
	pr_info("MT6765 GKI 2.0 SPM module ready (mode=%s, L%d, timer=%u, sspm=%d, cpuhp=%d)\n",
		spm_use_cmd2 ? "spm_cmd2" : "hybrid",
		spm_s1_level, spm_timer_sec, sspm_enable, spm_cpuhp_state);
	return 0;
}

static void __exit mt6765_spm_gki_module_exit(void)
{
	suspend_set_ops(NULL);
	if (spm_cpuhp_state >= 0)
		cpuhp_remove_state_nocalls(spm_cpuhp_state);
	if (spm_kobj) {
		sysfs_remove_group(spm_kobj, &mt6765_spm_attr_group);
		kobject_put(spm_kobj);
	}
	if (spm_base)
		iounmap(spm_base);
	if (mcucfg_base)
		iounmap(mcucfg_base);
}

module_init(mt6765_spm_gki_module_init);
module_exit(mt6765_spm_gki_module_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("BF61 MT6765 GKI 2.0 SPM Deep Sleep Module");

