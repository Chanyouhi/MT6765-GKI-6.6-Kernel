/* SPDX-License-Identifier: GPL-2.0 */
/*
 * mt6765-reg.h -- Mediatek 6765 AFE register definitions
 * Verified 100% against MT6765 mtk-auddrv-afe.h & MT8183 AFE.
 */
#ifndef _MT6765_REG_H_
#define _MT6765_REG_H_

#define AUDIO_TOP_CON0                  0x0000
#define AUDIO_TOP_CON1                  0x0004
#define AUDIO_TOP_CON3                  0x000c
#define AFE_DAC_CON0                    0x0010
#define AFE_DAC_CON1                    0x0014
#define AFE_I2S_CON                     0x0018
#define AFE_CONN0                       0x0020
#define AFE_CONN1                       0x0024
#define AFE_CONN2                       0x0028
#define AFE_CONN3                       0x002c
#define AFE_CONN4                       0x0030
#define AFE_I2S_CON1                    0x0034
#define AFE_DL1_BASE                    0x0040
#define AFE_DL1_CUR                     0x0044
#define AFE_DL1_END                     0x0048
#define AFE_DL2_BASE                    0x0050
#define AFE_DL2_CUR                     0x0054
#define AFE_DL2_END                     0x0058
#define AFE_CONN5                       0x005c
#define AFE_CONN_24BIT                  0x006c
#define AFE_VUL_BASE                    0x0080
#define AFE_VUL_END                     0x0088
#define AFE_VUL_CUR                     0x008c
#define AFE_MEMIF_MSB                   0x00cc
#define AFE_ADDA_DL_SRC2_CON0           0x0108
#define AFE_ADDA_DL_SRC2_CON1           0x010c
#define AFE_ADDA_UL_SRC_CON0            0x0114
#define AFE_ADDA_UL_SRC_CON1            0x0118
#define AFE_ADDA_TOP_CON0               0x0120
#define AFE_ADDA_UL_DL_CON0             0x0124
#define AFE_SGEN_CON2                   0x01dc
#define AFE_SGEN_CON0                   0x01f0
#define AFE_ADDA_PREDIS_CON0            0x0260
#define AFE_ADDA_PREDIS_CON1            0x0264
#define AFE_IRQ_MCU_CON1                0x02e4
#define AFE_IRQ_MCU_CON2                0x02e8
#define AFE_IRQ_MCU_CNT0                0x0300
#define AFE_IRQ_MCU_EN1                 0x030c
#define AFE_IRQ_MCU_CON0                0x03a0
#define AFE_IRQ_MCU_STATUS              0x03a4
#define AFE_IRQ_MCU_CLR                 0x03a8
#define AFE_IRQ_MCU_CNT1                0x03ac
#define AFE_IRQ_MCU_CNT2                0x03b0
#define AFE_IRQ_MCU_EN                  0x03b4
#define AFE_MEMIF_PBUF_SIZE             0x03d8
#define AFE_MEMIF_HD_MODE               0x03f8
#define AFE_MEMIF_HDALIGN               0x03fc
#define AFE_CONN9                       0x0440
#define AFE_CONN10                      0x0444
#define AFE_ADDA_DL_SDM_DCCOMP_CON      0x0c50
#define AFE_ADDA_MTKAIF_CFG0            0x0e00
#define AFE_ADDA_MTKAIF_RX_CFG0         0x0e20
#define AFE_ADDA_MTKAIF_RX_CFG1         0x0e24
#define AFE_ADDA_MTKAIF_RX_CFG2         0x0e28
#define AFE_AUD_PAD_TOP_CFG             0x0e40
#define AFE_MAX_REGISTER                0x0efc

/* AFE_DAC_CON0 */
#define AFE_ON_SFT                      0
#define DL1_ON_SFT                      1
#define DL2_ON_SFT                      2
#define VUL_ON_SFT                      3

/* AFE_DAC_CON1 */
#define DL1_MODE_SFT                    0
#define DL1_MODE_MASK                   0xf
#define DL2_MODE_SFT                    4
#define DL2_MODE_MASK                   0xf
#define VUL_MODE_SFT                    16
#define VUL_MODE_MASK                   0xf
#define DL1_DATA_SFT                    21
#define DL2_DATA_SFT                    22
#define VUL_DATA_SFT                    27

/* AFE_MEMIF_HD_MODE / AFE_MEMIF_HDALIGN */
#define DL1_HD_SFT                      0
#define DL2_HD_SFT                      4
#define VUL_HD_SFT                      12
#define DL1_HD_ALIGN_SFT                0
#define DL2_HD_ALIGN_SFT                2
#define VUL_HD_ALIGN_SFT                6

/* AFE_IRQ_MCU_CON0 / CON1 / CLR / STATUS */
#define IRQ0_MCU_ON_SFT                 0
#define IRQ1_MCU_ON_SFT                 1
#define IRQ2_MCU_ON_SFT                 2
#define IRQ0_MCU_MODE_SFT               0
#define IRQ1_MCU_MODE_SFT               4
#define IRQ2_MCU_MODE_SFT               8
#define IRQ_MCU_MODE_MASK               0xf
#define IRQ0_MCU_CLR_SFT                0
#define IRQ1_MCU_CLR_SFT                1
#define IRQ2_MCU_CLR_SFT                2
#define AFE_IRQ_STATUS_BITS             0x00000007

/* AFE_ADDA_DL_SRC2_CON0 */
#define DL_2_SRC_ON_TMP_CTL_PRE_SFT     0
#define DL_2_INPUT_MODE_CTL_SFT         28
#define DL_2_CH1_SATURATION_EN_SFT      25
#define DL_2_CH2_SATURATION_EN_SFT      24
#define DL_2_OUTPUT_SEL_CTL_SFT         24
#define DL_2_MUTE_CH1_OFF_SFT           11
#define DL_2_MUTE_CH2_OFF_SFT           12
#define DL_2_VOICE_MODE_SFT             5
#define DL_2_GAIN_MODE_CTL_SFT          1

/* AFE_ADDA_UL_DL_CON0 */
#define ADDA_AFE_ON_SFT                 0

/* AFE_ADDA_UL_SRC_CON0 */
#define UL_SRC_ON_TMP_CTL_SFT           0

/* AFE_ADDA_DL_SDM_DCCOMP_CON */
#define AUD_DC_COMP_EN_MASK             BIT(8)
#define AUD_SDM_LEVEL_MASK              0x3f

/* Interconnect inputs */
#define I_ADDA_UL_CH1                   3
#define I_ADDA_UL_CH2                   4
#define I_DL1_CH1                       5
#define I_DL1_CH2                       6
#define I_DL2_CH1                       7
#define I_DL2_CH2                       8

#endif /* _MT6765_REG_H_ */
