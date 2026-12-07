// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6765 / MT6762 2-cluster CPUFreq driver for Famue BF61
 *
 * Drives the two Cortex-A53 clusters via APMIXED ARMPLL_L (cpu0-3) and
 * ARMPLL (cpu4-7), parking the cluster clock mux on 26 MHz CLKSQ in
 * MCUCFG (0x10200000 + 0x7a0 / 0x7a4) during PLL retune, and sequencing
 * shared MT6357 vproc / vsram-proc rails (always keeping vsram >= vproc + 100 mV).
 */
#include <linux/clk.h>
#include <linux/cpufreq.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>

#define CKDIV_L			0x7a0
#define CKDIV_LL		0x7a4
#define MUX_SHIFT		9
#define MUX_MASK		(3u << MUX_SHIFT)
#define MUX_CLKSQ		0
#define MUX_ARMPLL		1

/* Keep voltage >= 800 mV (bootloader baseline) and vsram >= vproc + 100 mV */
#define MIN_VPROC_MV		800
#define MIN_VSRAM_MV		900
#define VSRAM_VPROC_DIFF_MV	100

struct mt6765_opp {
	unsigned int khz;
	unsigned int mv;
};

/* BF61 (MT6762 Helio P22/G25): Big cluster L (cpu0-3), 900 MHz .. 2.0 GHz */
static const struct mt6765_opp l_opps[] = {
	{  900000, 600 },
	{  979000, 618 },
	{ 1085000, 643 },
	{ 1218000, 675 },
	{ 1351000, 706 },
	{ 1484000, 737 },
	{ 1617000, 768 },
	{ 1814000, 837 },
	{ 1944000, 912 },
	{ 2001000, 950 },
};

/* BF61 (MT6762 Helio P22/G25): Little cluster LL (cpu4-7), 400 MHz .. 1.5 GHz */
static const struct mt6765_opp ll_opps[] = {
	{  400000, 600 },
	{  501000, 631 },
	{  542000, 643 },
	{  643000, 675 },
	{  745000, 706 },
	{  846000, 737 },
	{  948000, 768 },
	{ 1138000, 837 },
	{ 1314000, 912 },
	{ 1500000, 987 },
};

static struct cpufreq_frequency_table l_freq_table[ARRAY_SIZE(l_opps) + 1];
static struct cpufreq_frequency_table ll_freq_table[ARRAY_SIZE(ll_opps) + 1];

struct mt6765_cpufreq_ctx {
	struct device *dev;
	void __iomem *mcucfg;
	struct clk *pll[2];		/* 0 = L (cpu0-3), 1 = LL (cpu4-7) */
	struct regulator *vproc;
	struct regulator *vsram;
	unsigned int cur_khz[2];
	struct mutex lock;
};

static struct mt6765_cpufreq_ctx *g_ctx;

static unsigned int opp_need_mv(const struct mt6765_opp *t, size_t n,
				unsigned int khz)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (khz <= t[i].khz)
			return max_t(unsigned int, t[i].mv, MIN_VPROC_MV);
	}
	return max_t(unsigned int, t[n - 1].mv, MIN_VPROC_MV);
}

static unsigned int calc_shared_rail_mv(struct mt6765_cpufreq_ctx *ctx)
{
	unsigned int mv_l  = opp_need_mv(l_opps, ARRAY_SIZE(l_opps), ctx->cur_khz[0]);
	unsigned int mv_ll = opp_need_mv(ll_opps, ARRAY_SIZE(ll_opps), ctx->cur_khz[1]);

	return max(mv_l, mv_ll);
}

static int set_voltage_rails(struct mt6765_cpufreq_ctx *ctx, unsigned int mv)
{
	unsigned int sram_mv = max_t(unsigned int, MIN_VSRAM_MV, mv + VSRAM_VPROC_DIFF_MV);
	int cur_uv = regulator_get_voltage(ctx->vproc);
	int cur_mv = (cur_uv > 0) ? (cur_uv / 1000) : MIN_VPROC_MV;
	int cur_sram_uv = regulator_get_voltage(ctx->vsram);
	int cur_sram_mv = (cur_sram_uv > 0) ? (cur_sram_uv / 1000) : MIN_VSRAM_MV;
	int ret;

	if ((int)mv == cur_mv && cur_sram_mv >= (int)sram_mv)
		return 0;

	if ((int)mv >= cur_mv || cur_sram_mv < (int)sram_mv) {
		/* Rising: SRAM first, then VPROC */
		ret = regulator_set_voltage(ctx->vsram, sram_mv * 1000,
					    (sram_mv + 25) * 1000);
		if (ret)
			return ret;
		ret = regulator_set_voltage(ctx->vproc, mv * 1000,
					    (mv + 25) * 1000);
	} else {
		/* Falling: VPROC first, then SRAM */
		ret = regulator_set_voltage(ctx->vproc, mv * 1000,
					    (mv + 25) * 1000);
		if (ret)
			return ret;
		ret = regulator_set_voltage(ctx->vsram, sram_mv * 1000,
					    (sram_mv + 25) * 1000);
	}
	udelay(150);
	return ret;
}

static int mt6765_cpufreq_target_index(struct cpufreq_policy *policy,
				       unsigned int index)
{
	struct mt6765_cpufreq_ctx *ctx = g_ctx;
	int cl = (policy->cpu >= 4) ? 1 : 0;
	const struct mt6765_opp *t = cl ? ll_opps : l_opps;
	size_t n = cl ? ARRAY_SIZE(ll_opps) : ARRAY_SIZE(l_opps);
	void __iomem *div_reg;
	unsigned int old_khz, target_khz, mv_before, mv_after;
	u32 v;
	int ret = 0;

	if (!ctx || index >= n)
		return -EINVAL;

	target_khz = t[index].khz;
	div_reg = ctx->mcucfg + (cl ? CKDIV_LL : CKDIV_L);

	mutex_lock(&ctx->lock);
	old_khz = ctx->cur_khz[cl];
	if (old_khz == target_khz) {
		mutex_unlock(&ctx->lock);
		return 0;
	}

	mv_before = calc_shared_rail_mv(ctx);
	ctx->cur_khz[cl] = target_khz;
	mv_after = calc_shared_rail_mv(ctx);
	ctx->cur_khz[cl] = old_khz;

	if (mv_after > mv_before) {
		ret = set_voltage_rails(ctx, mv_after);
		if (ret) {
			dev_err(ctx->dev, "voltage raise to %u mV failed: %d\n",
				mv_after, ret);
			goto out_unlock;
		}
	}

	/* Park cluster mux on 26 MHz CLKSQ while ARMPLL retunes */
	v = readl(div_reg);
	writel((v & ~MUX_MASK) | (MUX_CLKSQ << MUX_SHIFT), div_reg);
	ret = clk_set_rate(ctx->pll[cl], (unsigned long)target_khz * 1000UL);
	udelay(50);
	v = readl(div_reg);
	writel((v & ~MUX_MASK) | (MUX_ARMPLL << MUX_SHIFT), div_reg);

	if (ret) {
		dev_err(ctx->dev, "cl%d clk_set_rate(%u kHz) failed: %d\n",
			cl, target_khz, ret);
		goto out_unlock;
	}

	ctx->cur_khz[cl] = target_khz;

	if (mv_after < mv_before)
		set_voltage_rails(ctx, mv_after);

out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static unsigned int mt6765_cpufreq_get(unsigned int cpu)
{
	struct mt6765_cpufreq_ctx *ctx = g_ctx;
	int cl = (cpu >= 4) ? 1 : 0;

	if (!ctx)
		return 0;
	return clk_get_rate(ctx->pll[cl]) / 1000;
}

static int mt6765_cpufreq_init(struct cpufreq_policy *policy)
{
	int cl = (policy->cpu >= 4) ? 1 : 0;
	int c;

	if (cl == 0) {
		for (c = 0; c < 4; c++)
			if (cpu_possible(c))
				cpumask_set_cpu(c, policy->cpus);
		policy->freq_table = l_freq_table;
	} else {
		for (c = 4; c < 8; c++)
			if (cpu_possible(c))
				cpumask_set_cpu(c, policy->cpus);
		policy->freq_table = ll_freq_table;
	}

	policy->cpuinfo.transition_latency = 500 * NSEC_PER_USEC;
	policy->cur = mt6765_cpufreq_get(policy->cpu);
	return 0;
}

static struct cpufreq_driver mt6765_cpufreq_driver = {
	.name		= "mt6765-cpufreq",
	.flags		= CPUFREQ_NEED_INITIAL_FREQ_CHECK |
			  CPUFREQ_IS_COOLING_DEV,
	.verify		= cpufreq_generic_frequency_table_verify,
	.target_index	= mt6765_cpufreq_target_index,
	.get		= mt6765_cpufreq_get,
	.init		= mt6765_cpufreq_init,
	.attr		= cpufreq_generic_attr,
};

static int mt6765_cpufreq_probe(struct platform_device *pdev)
{
	struct mt6765_cpufreq_ctx *ctx;
	size_t i;
	int ret;

	ctx = devm_kzalloc(&pdev->dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->dev = &pdev->dev;
	mutex_init(&ctx->lock);

	ctx->mcucfg = of_iomap(pdev->dev.of_node, 0);
	if (!ctx->mcucfg)
		return -ENOMEM;

	ctx->pll[0] = devm_clk_get(&pdev->dev, "pll_l");
	ctx->pll[1] = devm_clk_get(&pdev->dev, "pll_ll");
	if (IS_ERR(ctx->pll[0]))
		return dev_err_probe(&pdev->dev, PTR_ERR(ctx->pll[0]), "get pll_l\n");
	if (IS_ERR(ctx->pll[1]))
		return dev_err_probe(&pdev->dev, PTR_ERR(ctx->pll[1]), "get pll_ll\n");

	ctx->vproc = devm_regulator_get(&pdev->dev, "vproc");
	if (IS_ERR(ctx->vproc))
		return dev_err_probe(&pdev->dev, PTR_ERR(ctx->vproc), "get vproc\n");
	ctx->vsram = devm_regulator_get(&pdev->dev, "vsram");
	if (IS_ERR(ctx->vsram))
		return dev_err_probe(&pdev->dev, PTR_ERR(ctx->vsram), "get vsram\n");

	for (i = 0; i < ARRAY_SIZE(l_opps); i++) {
		l_freq_table[i].driver_data = i;
		l_freq_table[i].frequency = l_opps[i].khz;
	}
	l_freq_table[ARRAY_SIZE(l_opps)].frequency = CPUFREQ_TABLE_END;

	for (i = 0; i < ARRAY_SIZE(ll_opps); i++) {
		ll_freq_table[i].driver_data = i;
		ll_freq_table[i].frequency = ll_opps[i].khz;
	}
	ll_freq_table[ARRAY_SIZE(ll_opps)].frequency = CPUFREQ_TABLE_END;

	ctx->cur_khz[0] = clk_get_rate(ctx->pll[0]) / 1000;
	ctx->cur_khz[1] = clk_get_rate(ctx->pll[1]) / 1000;
	set_voltage_rails(ctx, calc_shared_rail_mv(ctx));
	g_ctx = ctx;

	ret = cpufreq_register_driver(&mt6765_cpufreq_driver);
	if (ret) {
		g_ctx = NULL;
		dev_err(&pdev->dev, "cpufreq_register_driver failed: %d\n", ret);
		return ret;
	}

	dev_info(&pdev->dev,
		 "MT6765/MT6762 CPUFreq ready: L(cpu0-3)=%u kHz [900..2001 MHz], LL(cpu4-7)=%u kHz [400..1500 MHz], vproc=%d mV, vsram=%d mV\n",
		 ctx->cur_khz[0], ctx->cur_khz[1],
		 regulator_get_voltage(ctx->vproc) / 1000,
		 regulator_get_voltage(ctx->vsram) / 1000);
	return 0;
}

static const struct of_device_id mt6765_cpufreq_of_match[] = {
	{ .compatible = "mediatek,mt6765-cpufreq" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6765_cpufreq_of_match);

static struct platform_driver mt6765_cpufreq_platdrv = {
	.probe = mt6765_cpufreq_probe,
	.driver = {
		.name = "mt6765-cpufreq",
		.of_match_table = mt6765_cpufreq_of_match,
	},
};
module_platform_driver(mt6765_cpufreq_platdrv);

MODULE_DESCRIPTION("MediaTek MT6765/MT6762 2-cluster CPUFreq driver");
MODULE_LICENSE("GPL");
