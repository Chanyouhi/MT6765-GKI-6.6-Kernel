/*
 * Copyright (C) 2016 MediaTek Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * Minimal stand-in for the vendor BTIF export header.
 *
 * The Bluetooth half of the combo is not ported: common_main/linux/stp_btif.c
 * needs the separate MediaTek "btif" driver (drivers/misc/mediatek/btif/),
 * which is not part of this import, so that object is left out of the build
 * (see common/Makefile).  btm_core.h and stp_btif.h still include this header
 * for the shared types, and the STP/BTM core uses the RX callback type, so
 * only the types and the few constants those headers reference are defined
 * here.  Nothing in the WLAN path depends on the missing functions.
 */

#ifndef _MTK_BTIF_EXP_H_
#define _MTK_BTIF_EXP_H_

#include "osal_typedef.h"

/* STP hands this callback to the BTIF RX path (see mtk_wcn_stp_rxcb_register). */
typedef INT32 (*MTK_WCN_BTIF_RX_CB)(const PUINT8 p_buf, UINT32 len);

enum _ENUM_BTIF_LPBK_MODE_ {
	BTIF_LPBK_DISABLE = 0,
	BTIF_LPBK_ENABLE
};

enum _ENUM_BTIF_DPIDLE_ {
	BTIF_DPIDLE_DISABLE = 0,
	BTIF_DPIDLE_ENABLE
};

enum _ENUM_BTIF_DBG_ID_ {
	BTIF_DUMP_LOG = 0,
	BTIF_DUMP_BTIF_IRQ,
	BTIF_DUMP_BTIF_REG
};

/* Used by the WMT control path only; values follow the vendor BTIF driver. */
/* BTIF_OWNER_NAME: stp_btif.c defines its own (port) */
#define BTIF_WAKEUP_IRQ 0x0
#define BTIF_WAK_ADDR_OFFSET 0x0
#define BTIF_RXD_BE_BLOCKED_DETECT 0


/* port: implemented by common_main/linux/btif_shim.c (8250-backed BTIF) */
struct task_struct;
INT32 mtk_wcn_btif_open(PINT8 owner, PULONG id);
INT32 mtk_wcn_btif_close(ULONG id);
INT32 mtk_wcn_btif_write(ULONG id, const PUINT8 buf, UINT32 len);
INT32 mtk_wcn_btif_rx_cb_register(ULONG id, MTK_WCN_BTIF_RX_CB cb);
INT32 mtk_wcn_btif_wakeup_consys(ULONG id);
INT32 mtk_wcn_btif_dpidle_ctrl(ULONG id, enum _ENUM_BTIF_DPIDLE_ en);
INT32 mtk_wcn_btif_loopback_ctrl(ULONG id, enum _ENUM_BTIF_LPBK_MODE_ en);
INT32 mtk_wcn_btif_dbg_ctrl(ULONG id, enum _ENUM_BTIF_DBG_ID_ flag);
MTK_WCN_BOOL mtk_wcn_btif_parser_wmt_evt(ULONG id, const PUINT8 str, UINT32 len);
INT32 mtk_btif_exp_rx_has_pending_data(ULONG id);
INT32 mtk_btif_exp_tx_has_pending_data(ULONG id);
struct task_struct *mtk_btif_exp_rx_thread_get(ULONG id);
void btif_shim_exit(void);

#endif /* _MTK_BTIF_EXP_H_ */
