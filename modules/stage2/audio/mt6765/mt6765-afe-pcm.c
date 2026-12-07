// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek MT6765 ALSA SoC AFE Platform & ADDA DAI Driver
 * Built cleanly on Linux 6.6 sound/soc/mediatek/common/ for Famue BF61.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/regmap.h>
#include <sound/soc.h>

#include "../common/mtk-afe-fe-dai.h"
#include "../common/mtk-afe-platform-driver.h"
#include "mt6765-afe-common.h"
#include "mt6765-reg.h"

#define MT6765_PCM_RATES (SNDRV_PCM_RATE_8000_48000 | SNDRV_PCM_RATE_88200 | \
			  SNDRV_PCM_RATE_96000 | SNDRV_PCM_RATE_176400 | \
			  SNDRV_PCM_RATE_192000)

#define MT6765_PCM_FORMATS (SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S24_LE | \
			    SNDRV_PCM_FMTBIT_S32_LE)

static const char * const mt6765_clk_names[MT6765_CLK_NUM] = {
	[MT6765_CLK_AUD_AFE]        = "aud_afe_clk",
	[MT6765_CLK_AUD_DAC]        = "aud_dac_clk",
	[MT6765_CLK_AUD_DAC_PREDIS] = "aud_dac_predis_clk",
	[MT6765_CLK_AUD_ADC]        = "aud_adc_clk",
	[MT6765_CLK_AUD_22M]        = "aud_apll22m_clk",
	[MT6765_CLK_AUD_APLL_TUNER] = "aud_apll1_tuner_clk",
	[MT6765_CLK_AUD_TML]        = "aud_tml_clk",
	[MT6765_CLK_INFRA_AUDIO]    = "aud_infra_clk",
	[MT6765_CLK_INFRA_AUDIO_26M]= "mtkaif_26m_clk",
};

static const struct snd_pcm_hardware mt6765_afe_hardware = {
	.info = SNDRV_PCM_INFO_MMAP |
		SNDRV_PCM_INFO_INTERLEAVED |
		SNDRV_PCM_INFO_MMAP_VALID,
	.formats = MT6765_PCM_FORMATS,
	.period_bytes_min = 256,
	.period_bytes_max = 4 * 48 * 1024,
	.periods_min = 2,
	.periods_max = 256,
	.buffer_bytes_max = 8 * 48 * 1024,
	.fifo_size = 0,
};

unsigned int mt6765_general_rate_transform(struct device *dev, unsigned int rate)
{
	switch (rate) {
	case 8000:   return 0;
	case 11025:  return 1;
	case 12000:  return 2;
	case 16000:  return 4;
	case 22050:  return 5;
	case 24000:  return 6;
	case 32000:  return 8;
	case 44100:  return 9;
	case 48000:  return 10;
	case 88200:  return 11;
	case 96000:  return 12;
	case 176400: return 13;
	case 192000: return 14;
	default:
		dev_warn(dev, "unsupported rate %u, fallback 48k\n", rate);
		return 10;
	}
}

static unsigned int mt6765_adda_dl_rate_transform(unsigned int rate)
{
	switch (rate) {
	case 8000:   return 0;
	case 11025:  return 1;
	case 12000:  return 2;
	case 16000:  return 3;
	case 22050:  return 4;
	case 24000:  return 5;
	case 32000:  return 6;
	case 44100:  return 7;
	case 48000:  return 8;
	case 96000:  return 9;
	case 192000: return 10;
	default:     return 8;
	}
}

static unsigned int mt6765_adda_ul_rate_transform(unsigned int rate)
{
	switch (rate) {
	case 8000:   return 0;
	case 16000:  return 1;
	case 32000:  return 2;
	case 48000:  return 3;
	case 96000:  return 4;
	case 192000: return 5;
	default:     return 3;
	}
}

static int mt6765_memif_fs(struct snd_pcm_substream *substream, unsigned int rate)
{
	struct snd_soc_pcm_runtime *rtd = asoc_substream_to_rtd(substream);
	struct snd_soc_component *component =
		snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);

	return mt6765_general_rate_transform(afe->dev, rate);
}

static int mt6765_irq_fs(struct snd_pcm_substream *substream, unsigned int rate)
{
	struct snd_soc_pcm_runtime *rtd = asoc_substream_to_rtd(substream);
	struct snd_soc_component *component =
		snd_soc_rtdcom_lookup(rtd, AFE_PCM_NAME);
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);

	return mt6765_general_rate_transform(afe->dev, rate);
}

static const struct mtk_base_memif_data mt6765_memif_data[MT6765_MEMIF_NUM] = {
	[MT6765_MEMIF_DL1] = {
		.name = "DL1",
		.id = MT6765_MEMIF_DL1,
		.reg_ofs_base = AFE_DL1_BASE,
		.reg_ofs_cur = AFE_DL1_CUR,
		.reg_ofs_end = AFE_DL1_END,
		.fs_reg = AFE_DAC_CON1,
		.fs_shift = DL1_MODE_SFT,
		.fs_maskbit = DL1_MODE_MASK,
		.mono_reg = AFE_DAC_CON1,
		.mono_shift = DL1_DATA_SFT,
		.enable_reg = AFE_DAC_CON0,
		.enable_shift = DL1_ON_SFT,
		.hd_reg = AFE_MEMIF_HD_MODE,
		.hd_align_reg = AFE_MEMIF_HDALIGN,
		.hd_shift = DL1_HD_SFT,
		.hd_align_mshift = DL1_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.msb_reg = -1,
		.msb_shift = -1,
	},
	[MT6765_MEMIF_DL2] = {
		.name = "DL2",
		.id = MT6765_MEMIF_DL2,
		.reg_ofs_base = AFE_DL2_BASE,
		.reg_ofs_cur = AFE_DL2_CUR,
		.reg_ofs_end = AFE_DL2_END,
		.fs_reg = AFE_DAC_CON1,
		.fs_shift = DL2_MODE_SFT,
		.fs_maskbit = DL2_MODE_MASK,
		.mono_reg = AFE_DAC_CON1,
		.mono_shift = DL2_DATA_SFT,
		.enable_reg = AFE_DAC_CON0,
		.enable_shift = DL2_ON_SFT,
		.hd_reg = AFE_MEMIF_HD_MODE,
		.hd_align_reg = AFE_MEMIF_HDALIGN,
		.hd_shift = DL2_HD_SFT,
		.hd_align_mshift = DL2_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.msb_reg = -1,
		.msb_shift = -1,
	},
	[MT6765_MEMIF_VUL] = {
		.name = "VUL",
		.id = MT6765_MEMIF_VUL,
		.reg_ofs_base = AFE_VUL_BASE,
		.reg_ofs_cur = AFE_VUL_CUR,
		.reg_ofs_end = AFE_VUL_END,
		.fs_reg = AFE_DAC_CON1,
		.fs_shift = VUL_MODE_SFT,
		.fs_maskbit = VUL_MODE_MASK,
		.mono_reg = AFE_DAC_CON1,
		.mono_shift = VUL_DATA_SFT,
		.enable_reg = AFE_DAC_CON0,
		.enable_shift = VUL_ON_SFT,
		.hd_reg = AFE_MEMIF_HD_MODE,
		.hd_align_reg = AFE_MEMIF_HDALIGN,
		.hd_shift = VUL_HD_SFT,
		.hd_align_mshift = VUL_HD_ALIGN_SFT,
		.agent_disable_reg = -1,
		.agent_disable_shift = -1,
		.msb_reg = -1,
		.msb_shift = -1,
	},
};

static const struct mtk_base_irq_data mt6765_irq_data[MT6765_IRQ_NUM] = {
	[MT6765_IRQ_0] = {
		.id = MT6765_IRQ_0,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT0,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = IRQ0_MCU_MODE_SFT,
		.irq_fs_maskbit = IRQ_MCU_MODE_MASK,
		.irq_en_reg = AFE_IRQ_MCU_CON0,
		.irq_en_shift = IRQ0_MCU_ON_SFT,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = IRQ0_MCU_CLR_SFT,
	},
	[MT6765_IRQ_1] = {
		.id = MT6765_IRQ_1,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT1,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = IRQ1_MCU_MODE_SFT,
		.irq_fs_maskbit = IRQ_MCU_MODE_MASK,
		.irq_en_reg = AFE_IRQ_MCU_CON0,
		.irq_en_shift = IRQ1_MCU_ON_SFT,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = IRQ1_MCU_CLR_SFT,
	},
	[MT6765_IRQ_2] = {
		.id = MT6765_IRQ_2,
		.irq_cnt_reg = AFE_IRQ_MCU_CNT2,
		.irq_cnt_shift = 0,
		.irq_cnt_maskbit = 0x3ffff,
		.irq_fs_reg = AFE_IRQ_MCU_CON1,
		.irq_fs_shift = IRQ2_MCU_MODE_SFT,
		.irq_fs_maskbit = IRQ_MCU_MODE_MASK,
		.irq_en_reg = AFE_IRQ_MCU_CON0,
		.irq_en_shift = IRQ2_MCU_ON_SFT,
		.irq_clr_reg = AFE_IRQ_MCU_CLR,
		.irq_clr_shift = IRQ2_MCU_CLR_SFT,
	},
};

/* --- ADDA BE DAI (MTKAIF Protocol 1 -> MT6357 Codec) --- */
static int mt6765_adda_hw_params(struct snd_pcm_substream *substream,
				 struct snd_pcm_hw_params *params,
				 struct snd_soc_dai *dai)
{
	struct mtk_base_afe *afe = snd_soc_dai_get_drvdata(dai);
	unsigned int rate = params_rate(params);

	/* MT6357 uses MTKAIF Protocol 1 (no loopback, no delay calibration) */
	regmap_write(afe->regmap, AFE_ADDA_MTKAIF_CFG0, 0x0);

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		unsigned int rate_idx = mt6765_adda_dl_rate_transform(rate);
		unsigned int con0 = (rate_idx << DL_2_INPUT_MODE_CTL_SFT) |
				    (0x03 << DL_2_OUTPUT_SEL_CTL_SFT) |
				    (0x03 << DL_2_MUTE_CH1_OFF_SFT) |
				    (0x01 << DL_2_GAIN_MODE_CTL_SFT);
		if (rate_idx == 0 || rate_idx == 3)
			con0 |= BIT(DL_2_VOICE_MODE_SFT);

		regmap_write(afe->regmap, AFE_ADDA_PREDIS_CON0, 0);
		regmap_write(afe->regmap, AFE_ADDA_PREDIS_CON1, 0);
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SRC2_CON0,
				   (u32)~BIT(DL_2_SRC_ON_TMP_CTL_PRE_SFT), con0);
		/* -0.3 dB optimal MediaTek gain */
		regmap_write(afe->regmap, AFE_ADDA_DL_SRC2_CON1, 0xf74f0000);
		/* SDM level normal (0x1d) */
		regmap_update_bits(afe->regmap, AFE_ADDA_DL_SDM_DCCOMP_CON,
				   AUD_SDM_LEVEL_MASK, 0x1d);
		/* Configure internal I2S1 DAC output (AFE_I2S_CON1) matching MT6765/MT8365 */
		regmap_update_bits(afe->regmap, AFE_I2S_CON1, (u32)~BIT(0),
				   (mt6765_general_rate_transform(afe->dev, rate) << 8) |
				   BIT(3) | BIT(1));
	} else {
		unsigned int ul_rate = mt6765_adda_ul_rate_transform(rate);
		unsigned int ul_con0 = (ul_rate << 17) | BIT(10);

		regmap_write(afe->regmap, AFE_AUD_PAD_TOP_CFG, 0x31);
		regmap_update_bits(afe->regmap, AFE_ADDA_TOP_CON0, BIT(0), 0);
		regmap_update_bits(afe->regmap, AFE_ADDA_UL_SRC_CON0,
				   (u32)~BIT(UL_SRC_ON_TMP_CTL_SFT), ul_con0);
		regmap_update_bits(afe->regmap, AFE_ADDA_MTKAIF_RX_CFG0, BIT(0), 0);
	}
	return 0;
}

static const struct snd_soc_dai_ops mt6765_adda_ops = {
	.hw_params = mt6765_adda_hw_params,
};

static struct snd_soc_dai_driver mt6765_dai_drivers[MT6765_DAI_NUM] = {
	[MT6765_MEMIF_DL1] = {
		.name = "DL1",
		.id = MT6765_MEMIF_DL1,
		.playback = {
			.stream_name = "DL1",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MT6765_PCM_RATES,
			.formats = MT6765_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	[MT6765_MEMIF_DL2] = {
		.name = "DL2",
		.id = MT6765_MEMIF_DL2,
		.playback = {
			.stream_name = "DL2",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MT6765_PCM_RATES,
			.formats = MT6765_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	[MT6765_MEMIF_VUL] = {
		.name = "VUL",
		.id = MT6765_MEMIF_VUL,
		.capture = {
			.stream_name = "VUL",
			.channels_min = 1,
			.channels_max = 2,
			.rates = MT6765_PCM_RATES,
			.formats = MT6765_PCM_FORMATS,
		},
		.ops = &mtk_afe_fe_ops,
	},
	[MT6765_DAI_ADDA] = {
		.name = "ADDA",
		.id = MT6765_DAI_ADDA,
		.playback = {
			.stream_name = "ADDA Playback",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_8000_48000 | SNDRV_PCM_RATE_96000 |
				 SNDRV_PCM_RATE_192000,
			.formats = MT6765_PCM_FORMATS,
		},
		.capture = {
			.stream_name = "ADDA Capture",
			.channels_min = 1,
			.channels_max = 2,
			.rates = SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 |
				 SNDRV_PCM_RATE_32000 | SNDRV_PCM_RATE_48000,
			.formats = MT6765_PCM_FORMATS,
		},
		.ops = &mt6765_adda_ops,
	},
};

/* Interconnect mixers: DL1/DL2 -> O03/O04 (ADDA_DL) and ADDA_UL -> O09/O10 (VUL) */
static const struct snd_kcontrol_new mt6765_adda_dl_ch1_mix[] = {
	SOC_DAPM_SINGLE("DL1_CH1", AFE_CONN3, I_DL1_CH1, 1, 0),
	SOC_DAPM_SINGLE("DL2_CH1", AFE_CONN3, I_DL2_CH1, 1, 0),
};

static const struct snd_kcontrol_new mt6765_adda_dl_ch2_mix[] = {
	SOC_DAPM_SINGLE("DL1_CH2", AFE_CONN4, I_DL1_CH2, 1, 0),
	SOC_DAPM_SINGLE("DL2_CH2", AFE_CONN4, I_DL2_CH2, 1, 0),
};

static const struct snd_kcontrol_new mt6765_vul_ch1_mix[] = {
	SOC_DAPM_SINGLE("ADDA_UL_CH1", AFE_CONN9, I_ADDA_UL_CH1, 1, 0),
};

static const struct snd_kcontrol_new mt6765_vul_ch2_mix[] = {
	SOC_DAPM_SINGLE("ADDA_UL_CH2", AFE_CONN10, I_ADDA_UL_CH2, 1, 0),
};

static const struct snd_soc_dapm_widget mt6765_afe_widgets[] = {
	SND_SOC_DAPM_SUPPLY("AFE_ON", AFE_DAC_CON0, AFE_ON_SFT, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY("ADDA_AFE_ON", AFE_ADDA_UL_DL_CON0, ADDA_AFE_ON_SFT, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY("ADDA_DL_SRC_ON", AFE_ADDA_DL_SRC2_CON0,
			    DL_2_SRC_ON_TMP_CTL_PRE_SFT, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY("I2S1_DAC_ON", AFE_I2S_CON1, 0, 0, NULL, 0),
	SND_SOC_DAPM_SUPPLY("ADDA_UL_SRC_ON", AFE_ADDA_UL_SRC_CON0,
			    UL_SRC_ON_TMP_CTL_SFT, 0, NULL, 0),

	SND_SOC_DAPM_MIXER("ADDA_DL_CH1", SND_SOC_NOPM, 0, 0,
			   mt6765_adda_dl_ch1_mix, ARRAY_SIZE(mt6765_adda_dl_ch1_mix)),
	SND_SOC_DAPM_MIXER("ADDA_DL_CH2", SND_SOC_NOPM, 0, 0,
			   mt6765_adda_dl_ch2_mix, ARRAY_SIZE(mt6765_adda_dl_ch2_mix)),
	SND_SOC_DAPM_MIXER("VUL_CH1", SND_SOC_NOPM, 0, 0,
			   mt6765_vul_ch1_mix, ARRAY_SIZE(mt6765_vul_ch1_mix)),
	SND_SOC_DAPM_MIXER("VUL_CH2", SND_SOC_NOPM, 0, 0,
			   mt6765_vul_ch2_mix, ARRAY_SIZE(mt6765_vul_ch2_mix)),
};

static const struct snd_soc_dapm_route mt6765_afe_routes[] = {
	{"DL1", NULL, "AFE_ON"},
	{"DL2", NULL, "AFE_ON"},
	{"VUL", NULL, "AFE_ON"},

	{"ADDA_DL_CH1", "DL1_CH1", "DL1"},
	{"ADDA_DL_CH2", "DL1_CH2", "DL1"},
	{"ADDA_DL_CH1", "DL2_CH1", "DL2"},
	{"ADDA_DL_CH2", "DL2_CH2", "DL2"},

	{"ADDA Playback", NULL, "ADDA_DL_CH1"},
	{"ADDA Playback", NULL, "ADDA_DL_CH2"},
	{"ADDA Playback", NULL, "ADDA_AFE_ON"},
	{"ADDA Playback", NULL, "ADDA_DL_SRC_ON"},
	{"ADDA Playback", NULL, "I2S1_DAC_ON"},

	{"VUL_CH1", "ADDA_UL_CH1", "ADDA Capture"},
	{"VUL_CH2", "ADDA_UL_CH2", "ADDA Capture"},
	{"VUL", NULL, "VUL_CH1"},
	{"VUL", NULL, "VUL_CH2"},
	{"ADDA Capture", NULL, "ADDA_AFE_ON"},
	{"ADDA Capture", NULL, "ADDA_UL_SRC_ON"},
};

static int mt6765_afe_component_probe(struct snd_soc_component *component)
{
	struct mtk_base_afe *afe = snd_soc_component_get_drvdata(component);

	snd_soc_component_init_regmap(component, afe->regmap);
	return 0;
}

static const struct snd_soc_component_driver mt6765_afe_dai_component = {
	.name = "mt6765-afe-dai",
	.probe = mt6765_afe_component_probe,
	.dapm_widgets = mt6765_afe_widgets,
	.num_dapm_widgets = ARRAY_SIZE(mt6765_afe_widgets),
	.dapm_routes = mt6765_afe_routes,
	.num_dapm_routes = ARRAY_SIZE(mt6765_afe_routes),
};

static irqreturn_t mt6765_afe_irq_handler(int irq_id, void *dev)
{
	struct mtk_base_afe *afe = dev;
	unsigned int status = 0, mcu_en = 0, status_mcu;
	int i;

	regmap_read(afe->regmap, AFE_IRQ_MCU_EN, &mcu_en);
	regmap_read(afe->regmap, AFE_IRQ_MCU_STATUS, &status);
	status_mcu = status & mcu_en & AFE_IRQ_STATUS_BITS;

	if (!status_mcu) {
		regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, status & AFE_IRQ_STATUS_BITS);
		return IRQ_NONE;
	}

	for (i = 0; i < MT6765_MEMIF_NUM; i++) {
		struct mtk_base_afe_memif *memif = &afe->memif[i];
		struct mtk_base_afe_irq *irq;

		if (!memif->substream || memif->irq_usage < 0)
			continue;

		irq = &afe->irqs[memif->irq_usage];
		if (status_mcu & BIT(irq->irq_data->irq_clr_shift))
			snd_pcm_period_elapsed(memif->substream);
	}

	regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, status_mcu);
	return IRQ_HANDLED;
}

static int mt6765_afe_runtime_resume(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6765_afe_private *priv = afe->platform_priv;
	int i, ret;

	for (i = 0; i < MT6765_CLK_NUM; i++) {
		if (!priv->clk[i])
			continue;
		ret = clk_prepare_enable(priv->clk[i]);
		if (ret) {
			dev_err(dev, "enable clk %s failed: %d\n", mt6765_clk_names[i], ret);
			return ret;
		}
	}
	/* Route IRQ0/1/2 to AP MCU & ensure O03/O04 24-bit path enabled */
	regmap_update_bits(afe->regmap, AFE_CONN_24BIT, BIT(3) | BIT(4),
			   BIT(3) | BIT(4));
	regmap_update_bits(afe->regmap, AFE_IRQ_MCU_EN, AFE_IRQ_STATUS_BITS,
			   AFE_IRQ_STATUS_BITS);
	return 0;
}

static int mt6765_afe_runtime_suspend(struct device *dev)
{
	struct mtk_base_afe *afe = dev_get_drvdata(dev);
	struct mt6765_afe_private *priv = afe->platform_priv;
	int i;

	for (i = MT6765_CLK_NUM - 1; i >= 0; i--) {
		if (priv->clk[i])
			clk_disable_unprepare(priv->clk[i]);
	}
	return 0;
}

static int mt6765_afe_pcm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mtk_base_afe *afe;
	struct mt6765_afe_private *priv;
	int i, irq_id, ret;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	afe = devm_kzalloc(dev, sizeof(*afe), GFP_KERNEL);
	if (!afe)
		return -ENOMEM;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	afe->dev = dev;
	afe->platform_priv = priv;
	afe->preallocate_buffers = true;
	platform_set_drvdata(pdev, afe);

	for (i = 0; i < MT6765_CLK_NUM; i++) {
		priv->clk[i] = devm_clk_get(dev, mt6765_clk_names[i]);
		if (IS_ERR(priv->clk[i]))
			return dev_err_probe(dev, PTR_ERR(priv->clk[i]),
					     "failed to get clk %s\n",
					     mt6765_clk_names[i]);
	}

	afe->regmap = syscon_node_to_regmap(dev->parent->of_node);
	if (IS_ERR(afe->regmap))
		return dev_err_probe(dev, PTR_ERR(afe->regmap),
				     "failed to get parent syscon regmap\n");

	afe->memif_size = MT6765_MEMIF_NUM;
	afe->memif = devm_kcalloc(dev, afe->memif_size, sizeof(*afe->memif), GFP_KERNEL);
	if (!afe->memif)
		return -ENOMEM;
	for (i = 0; i < afe->memif_size; i++) {
		afe->memif[i].data = &mt6765_memif_data[i];
		afe->memif[i].irq_usage = -1;
	}
	/* Fixed IRQ assignments: DL1->IRQ1, DL2->IRQ2, VUL->IRQ0 */
	afe->memif[MT6765_MEMIF_DL1].const_irq = 1;
	afe->memif[MT6765_MEMIF_DL1].irq_usage = MT6765_IRQ_1;
	afe->memif[MT6765_MEMIF_DL2].const_irq = 1;
	afe->memif[MT6765_MEMIF_DL2].irq_usage = MT6765_IRQ_2;
	afe->memif[MT6765_MEMIF_VUL].const_irq = 1;
	afe->memif[MT6765_MEMIF_VUL].irq_usage = MT6765_IRQ_0;

	afe->irqs_size = MT6765_IRQ_NUM;
	afe->irqs = devm_kcalloc(dev, afe->irqs_size, sizeof(*afe->irqs), GFP_KERNEL);
	if (!afe->irqs)
		return -ENOMEM;
	for (i = 0; i < afe->irqs_size; i++)
		afe->irqs[i].irq_data = &mt6765_irq_data[i];

	mutex_init(&afe->irq_alloc_lock);

	irq_id = platform_get_irq(pdev, 0);
	if (irq_id < 0)
		return irq_id;

	ret = devm_request_irq(dev, irq_id, mt6765_afe_irq_handler,
			       IRQF_TRIGGER_NONE, "mt6765-afe", afe);
	if (ret)
		return ret;

	afe->mtk_afe_hardware = &mt6765_afe_hardware;
	afe->memif_fs = mt6765_memif_fs;
	afe->irq_fs = mt6765_irq_fs;
	afe->runtime_resume = mt6765_afe_runtime_resume;
	afe->runtime_suspend = mt6765_afe_runtime_suspend;
	afe->dai_drivers = mt6765_dai_drivers;
	afe->num_dai_drivers = ARRAY_SIZE(mt6765_dai_drivers);

	pm_runtime_enable(dev);

	/* Enable clocks briefly to set default DL1->ADDA path & clear stale IRQs */
	ret = pm_runtime_resume_and_get(dev);
	if (ret)
		goto err_pm;
	regmap_write(afe->regmap, AFE_IRQ_MCU_CLR, 0xffff);
	regmap_update_bits(afe->regmap, AFE_CONN3, BIT(I_DL1_CH1), BIT(I_DL1_CH1));
	regmap_update_bits(afe->regmap, AFE_CONN4, BIT(I_DL1_CH2), BIT(I_DL1_CH2));
	/* Keep base audio clocks enabled while AFE component is registered */

	ret = devm_snd_soc_register_component(dev, &mtk_afe_pcm_platform, NULL, 0);
	if (ret)
		goto err_pm;

	ret = devm_snd_soc_register_component(dev, &mt6765_afe_dai_component,
					      afe->dai_drivers, afe->num_dai_drivers);
	if (ret)
		goto err_pm;

	dev_info(dev, "MT6765 AFE PCM + ADDA ready (irq=%d)\n", irq_id);
	return 0;

err_pm:
	pm_runtime_disable(dev);
	return ret;
}

static void mt6765_afe_pcm_remove(struct platform_device *pdev)
{
	pm_runtime_disable(&pdev->dev);
}

static const struct dev_pm_ops mt6765_afe_pm_ops = {
	SET_RUNTIME_PM_OPS(mt6765_afe_runtime_suspend,
			   mt6765_afe_runtime_resume, NULL)
};

static const struct of_device_id mt6765_afe_dt_match[] = {
	{ .compatible = "mediatek,mt6765-audio" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6765_afe_dt_match);

static struct platform_driver mt6765_afe_pcm_driver = {
	.driver = {
		.name = "mt6765-audio",
		.of_match_table = mt6765_afe_dt_match,
		.pm = &mt6765_afe_pm_ops,
	},
	.probe = mt6765_afe_pcm_probe,
	.remove_new = mt6765_afe_pcm_remove,
};
module_platform_driver(mt6765_afe_pcm_driver);

MODULE_DESCRIPTION("MediaTek MT6765 ALSA SoC AFE Driver");
MODULE_LICENSE("GPL");
