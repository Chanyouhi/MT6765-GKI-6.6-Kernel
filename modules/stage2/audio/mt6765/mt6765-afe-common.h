/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MT6765_AFE_COMMON_H_
#define _MT6765_AFE_COMMON_H_

#include <sound/soc.h>
#include <linux/clk.h>
#include "../common/mtk-base-afe.h"

enum {
	MT6765_MEMIF_DL1,
	MT6765_MEMIF_DL2,
	MT6765_MEMIF_VUL,
	MT6765_MEMIF_NUM,
	MT6765_DAI_ADDA = MT6765_MEMIF_NUM,
	MT6765_DAI_NUM,
};

enum {
	MT6765_IRQ_0,
	MT6765_IRQ_1,
	MT6765_IRQ_2,
	MT6765_IRQ_NUM,
};

enum {
	MT6765_CLK_AUD_AFE,
	MT6765_CLK_AUD_DAC,
	MT6765_CLK_AUD_DAC_PREDIS,
	MT6765_CLK_AUD_ADC,
	MT6765_CLK_AUD_22M,
	MT6765_CLK_AUD_APLL_TUNER,
	MT6765_CLK_AUD_TML,
	MT6765_CLK_INFRA_AUDIO,
	MT6765_CLK_INFRA_AUDIO_26M,
	MT6765_CLK_NUM,
};

struct mt6765_afe_private {
	struct clk *clk[MT6765_CLK_NUM];
};

unsigned int mt6765_general_rate_transform(struct device *dev, unsigned int rate);

#endif /* _MT6765_AFE_COMMON_H_ */
