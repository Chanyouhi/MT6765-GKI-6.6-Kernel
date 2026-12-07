// SPDX-License-Identifier: GPL-2.0
/*
 * Famue BF61 (MT6765 + MT6357) ALSA SoC Machine Driver
 * Supports MT6357 3.5mm Headphones (HPL/HPR) + External Speaker Amp (GPIO159 via Line out)
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/irqflags.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <sound/soc.h>

struct mt6765_mt6357_priv {
	struct gpio_desc *extamp_gpio;
};

static int bf61_extamp_event(struct snd_soc_dapm_widget *w,
			     struct snd_kcontrol *kcontrol, int event)
{
	struct snd_soc_card *card = w->dapm->card;
	struct mt6765_mt6357_priv *priv = snd_soc_card_get_drvdata(card);

	if (!priv->extamp_gpio)
		return 0;

	switch (event) {
	case SND_SOC_DAPM_POST_PMU:
		/* Exact stock 4.19 AudDrv_GPIO_EXTAMP_Select(1, 3) 3-pulse PA init */
		gpiod_set_value_cansleep(priv->extamp_gpio, 0);
		usleep_range(1000, 2000);
		if (!gpiod_cansleep(priv->extamp_gpio)) {
			unsigned long flags;
			int i;

			local_irq_save(flags);
			for (i = 0; i < 3; i++) {
				gpiod_set_value(priv->extamp_gpio, 0);
				udelay(2);
				gpiod_set_value(priv->extamp_gpio, 1);
				udelay(2);
			}
			local_irq_restore(flags);
		} else {
			gpiod_set_value_cansleep(priv->extamp_gpio, 1);
		}
		usleep_range(5000, 10000);
		break;
	case SND_SOC_DAPM_PRE_PMD:
		gpiod_set_value_cansleep(priv->extamp_gpio, 0);
		usleep_range(500, 1000);
		break;
	default:
		break;
	}
	return 0;
}

static const struct snd_soc_dapm_widget bf61_dapm_widgets[] = {
	SND_SOC_DAPM_SPK("Ext Speaker", bf61_extamp_event),
	SND_SOC_DAPM_HP("Headphone", NULL),
};

static const struct snd_soc_dapm_route bf61_dapm_routes[] = {
	{"Ext Speaker", NULL, "Line out"},
	{"Headphone", NULL, "Headphones"},
};

static const struct snd_kcontrol_new bf61_controls[] = {
	SOC_DAPM_PIN_SWITCH("Ext Speaker"),
	SOC_DAPM_PIN_SWITCH("Headphone"),
};

SND_SOC_DAILINK_DEFS(playback1,
	DAILINK_COMP_ARRAY(COMP_CPU("DL1")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(playback2,
	DAILINK_COMP_ARRAY(COMP_CPU("DL2")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(capture1,
	DAILINK_COMP_ARRAY(COMP_CPU("VUL")),
	DAILINK_COMP_ARRAY(COMP_DUMMY()),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

SND_SOC_DAILINK_DEFS(primary_codec,
	DAILINK_COMP_ARRAY(COMP_CPU("ADDA")),
	DAILINK_COMP_ARRAY(COMP_CODEC("mt6357-sound", "mt6357-snd-codec-aif1")),
	DAILINK_COMP_ARRAY(COMP_EMPTY()));

static struct snd_soc_dai_link mt6765_mt6357_dai_links[] = {
	{
		.name = "Playback_1",
		.stream_name = "Playback_1",
		.trigger = {SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE},
		.dynamic = 1,
		.dpcm_playback = 1,
		SND_SOC_DAILINK_REG(playback1),
	},
	{
		.name = "Playback_2",
		.stream_name = "Playback_2",
		.trigger = {SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE},
		.dynamic = 1,
		.dpcm_playback = 1,
		SND_SOC_DAILINK_REG(playback2),
	},
	{
		.name = "Capture_1",
		.stream_name = "Capture_1",
		.trigger = {SND_SOC_DPCM_TRIGGER_PRE, SND_SOC_DPCM_TRIGGER_PRE},
		.dynamic = 1,
		.dpcm_capture = 1,
		SND_SOC_DAILINK_REG(capture1),
	},
	{
		.name = "Primary Codec",
		.no_pcm = 1,
		.dpcm_playback = 1,
		.dpcm_capture = 1,
		.ignore_suspend = 1,
		SND_SOC_DAILINK_REG(primary_codec),
	},
};

static struct snd_soc_card mt6765_mt6357_card = {
	.name = "bf61-mt6357",
	.owner = THIS_MODULE,
	.dai_link = mt6765_mt6357_dai_links,
	.num_links = ARRAY_SIZE(mt6765_mt6357_dai_links),
	.controls = bf61_controls,
	.num_controls = ARRAY_SIZE(bf61_controls),
	.dapm_widgets = bf61_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(bf61_dapm_widgets),
	.dapm_routes = bf61_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(bf61_dapm_routes),
};

static int mt6765_mt6357_probe(struct platform_device *pdev)
{
	struct snd_soc_card *card = &mt6765_mt6357_card;
	struct device_node *platform_node;
	struct mt6765_mt6357_priv *priv;
	struct snd_soc_dai_link *dai_link;
	int i, ret;

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->extamp_gpio = devm_gpiod_get_optional(&pdev->dev, "extamp", GPIOD_OUT_LOW);
	if (IS_ERR(priv->extamp_gpio))
		return dev_err_probe(&pdev->dev, PTR_ERR(priv->extamp_gpio),
				     "failed to get extamp gpio\n");

	platform_node = of_parse_phandle(pdev->dev.of_node, "mediatek,platform", 0);
	if (!platform_node) {
		dev_err(&pdev->dev, "missing mediatek,platform phandle\n");
		return -EINVAL;
	}

	for_each_card_prelinks(card, i, dai_link) {
		if (!dai_link->platforms->name)
			dai_link->platforms->of_node = platform_node;
	}

	card->dev = &pdev->dev;
	snd_soc_card_set_drvdata(card, priv);

	ret = devm_snd_soc_register_card(&pdev->dev, card);
	of_node_put(platform_node);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "register card failed\n");

	dev_info(&pdev->dev, "BF61 MT6765+MT6357 sound card registered!\n");
	return 0;
}

static const struct of_device_id mt6765_mt6357_dt_match[] = {
	{ .compatible = "mediatek,mt6765-mt6357" },
	{ }
};
MODULE_DEVICE_TABLE(of, mt6765_mt6357_dt_match);

static struct platform_driver mt6765_mt6357_driver = {
	.driver = {
		.name = "mt6765-mt6357",
		.of_match_table = mt6765_mt6357_dt_match,
	},
	.probe = mt6765_mt6357_probe,
};
module_platform_driver(mt6765_mt6357_driver);

MODULE_DESCRIPTION("Famue BF61 MT6765 + MT6357 ALSA SoC Machine Driver");
MODULE_LICENSE("GPL");
