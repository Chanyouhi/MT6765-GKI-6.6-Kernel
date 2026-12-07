// SPDX-License-Identifier: GPL-2.0
/*
 * BF61 GKI 2.0 pure-KMI replacement for the vendor MediaTek BTIF driver.
 * Drives MT6765 BTIF@1100c000 directly via MMIO + threaded GIC SPI 112 IRQ
 * (16550-compatible 32-bit registers: RBR/THR/IER/FCR/FAKELCR/LSR/TRI_LVL/WAK),
 * eliminating filp_open("/dev/ttyS*"), tty_ldisc, and non-KMI VFS calls.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqdomain.h>
#include <linux/kthread.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/spinlock.h>
#include <dt-bindings/clock/mt6765-clk.h>
#include <dt-bindings/interrupt-controller/arm-gic.h>
#include <dt-bindings/interrupt-controller/irq.h>
#include "osal_typedef.h"
#include "mtk_btif_exp.h"

#define BTIF_BASE	0x1100c000
#define BTIF_SPI	112		/* <GIC_SPI 0x70 IRQ_TYPE_LEVEL_LOW> */

/* 16550-compatible 32-bit spaced registers (regshift = 2) */
#define BTIF_RBR	0x00		/* RX Buffer Register (R) */
#define BTIF_THR	0x00		/* TX Holding Register (W) */
#define BTIF_IER	0x04		/* Interrupt Enable Register */
#define BTIF_IIR	0x08		/* Interrupt ID Register (R) */
#define BTIF_FCR	0x08		/* FIFO Control Register (W) */
#define BTIF_FAKELCR	0x0c		/* 0 = normal mode */
#define BTIF_LSR	0x14		/* Line Status Register */
#define BTIF_SLEEP_EN	0x48		/* 0 = disable sleep */
#define BTIF_DMA_EN	0x4c		/* 0 = PIO mode */
#define BTIF_TRI_LVL	0x60		/* TX threshold [3:0], RX threshold [6:4] */
#define BTIF_WAK	0x64		/* bit0 = wake CONNSYS */

#define BTIF_IER_RX	BIT(0)
#define BTIF_FCR_INIT	(BIT(0) | BIT(1) | BIT(2)) /* ENABLE | CLR_RX | CLR_TX */
#define BTIF_LSR_DR	BIT(0)
#define BTIF_LSR_THRE	BIT(5)
#define BTIF_LSR_TEMT	BIT(6)
#define BTIF_TX_THRE	8
#define BTIF_ID		1UL

static struct {
	bool hw_inited;
	bool opened;
	int irq;
	struct clk *clk;
	void __iomem *base;
	spinlock_t tx_lock;
	MTK_WCN_BTIF_RX_CB rx_cb;
	struct task_struct *rxd;
} sh;

static bool rxdump, txdump;
module_param(rxdump, bool, 0644);
module_param(txdump, bool, 0644);

static irqreturn_t btif_irq_thread(int irq, void *dev_id)
{
	u8 buf[512];
	size_t n;
	MTK_WCN_BTIF_RX_CB cb;

	if (!sh.base)
		return IRQ_NONE;

	/* Read IIR to acknowledge any pending status */
	(void)readl(sh.base + BTIF_IIR);

	for (;;) {
		n = 0;
		while (n < sizeof(buf) && (readl(sh.base + BTIF_LSR) & BTIF_LSR_DR))
			buf[n++] = (u8)(readl(sh.base + BTIF_RBR) & 0xff);
		if (!n)
			break;
		if (rxdump)
			print_hex_dump(KERN_INFO, "[BTIF-RX] ", DUMP_PREFIX_OFFSET,
				       16, 1, buf, min_t(size_t, n, 64), false);
		cb = READ_ONCE(sh.rx_cb);
		if (cb)
			cb((const PUINT8)buf, n);
	}
	return IRQ_HANDLED;
}

static int rxd_fn(void *unused)
{
	while (!kthread_should_stop()) {
		set_current_state(TASK_INTERRUPTIBLE);
		schedule();
	}
	__set_current_state(TASK_RUNNING);
	return 0;
}

static int shim_hw_init(void)
{
	struct of_phandle_args clkspec = { .args_count = 1, .args = { CLK_IFR_BTIF } };
	struct irq_fwspec fw = { .param_count = 3,
				 .param = { GIC_SPI, BTIF_SPI, IRQ_TYPE_LEVEL_LOW } };
	struct device_node *np;
	int ret;

	spin_lock_init(&sh.tx_lock);

	clkspec.np = of_find_compatible_node(NULL, NULL, "mediatek,mt6765-infracfg");
	sh.clk = clkspec.np ? of_clk_get_from_provider(&clkspec) : ERR_PTR(-ENODEV);
	of_node_put(clkspec.np);
	if (IS_ERR(sh.clk))
		return PTR_ERR(sh.clk);

	ret = clk_prepare_enable(sh.clk);
	if (ret)
		goto put_clk;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6577-sysirq");
	fw.fwnode = of_fwnode_handle(np);
	sh.irq = np ? irq_create_fwspec_mapping(&fw) : 0;
	of_node_put(np);
	if (!sh.irq) {
		ret = -ENXIO;
		goto off_clk;
	}

	sh.base = ioremap(BTIF_BASE, 0x1000);
	if (!sh.base) {
		ret = -ENOMEM;
		goto off_clk;
	}

	/* Ensure IRQs are masked before requesting IRQ */
	writel(0, sh.base + BTIF_IER);
	writel(0, sh.base + BTIF_FAKELCR);
	writel(0, sh.base + BTIF_SLEEP_EN);
	writel(0, sh.base + BTIF_DMA_EN);
	writel(BTIF_FCR_INIT, sh.base + BTIF_FCR);
	writel(BTIF_TX_THRE | (1 << 4), sh.base + BTIF_TRI_LVL);

	ret = request_threaded_irq(sh.irq, NULL, btif_irq_thread,
				   IRQF_TRIGGER_LOW | IRQF_ONESHOT,
				   "mtk_btif_shim", NULL);
	if (ret) {
		pr_err("[BTIF-SHIM] request_threaded_irq(%d) failed %d\n", sh.irq, ret);
		goto unmap;
	}

	sh.hw_inited = true;
	pr_info("[BTIF-SHIM] direct MMIO init OK (irq=%d)\n", sh.irq);
	return 0;

unmap:
	iounmap(sh.base);
	sh.base = NULL;
off_clk:
	clk_disable_unprepare(sh.clk);
put_clk:
	clk_put(sh.clk);
	sh.clk = NULL;
	return ret;
}

INT32 mtk_wcn_btif_open(PINT8 owner, PULONG id)
{
	int ret;

	if (sh.opened)
		return -EBUSY;
	if (!sh.hw_inited) {
		ret = shim_hw_init();
		if (ret) {
			pr_err("[BTIF-SHIM] hw init failed %d\n", ret);
			return ret;
		}
	}

	/* Reset FIFOs and enable RX interrupt */
	writel(0, sh.base + BTIF_FAKELCR);
	writel(0, sh.base + BTIF_SLEEP_EN);
	writel(0, sh.base + BTIF_DMA_EN);
	writel(BTIF_FCR_INIT, sh.base + BTIF_FCR);
	writel(BTIF_TX_THRE | (1 << 4), sh.base + BTIF_TRI_LVL);
	while (readl(sh.base + BTIF_LSR) & BTIF_LSR_DR)
		(void)readl(sh.base + BTIF_RBR);
	writel(BTIF_IER_RX, sh.base + BTIF_IER);

	if (!sh.rxd)
		sh.rxd = kthread_run(rxd_fn, NULL, "btif_rxd");
	sh.opened = true;
	*id = BTIF_ID;
	pr_info("[BTIF-SHIM] opened by %s (direct MMIO)\n", owner);
	return 0;
}

INT32 mtk_wcn_btif_close(ULONG id)
{
	WRITE_ONCE(sh.rx_cb, NULL);
	if (sh.base)
		writel(0, sh.base + BTIF_IER);
	sh.opened = false;
	return 0;
}

INT32 mtk_wcn_btif_write(ULONG id, const PUINT8 buf, UINT32 len)
{
	unsigned long flags;
	UINT32 i;

	if (!sh.opened || !sh.base)
		return -ENODEV;
	if (txdump)
		print_hex_dump(KERN_INFO, "[BTIF-TX] ", DUMP_PREFIX_OFFSET,
			       16, 1, buf, min_t(u32, len, 32), false);

	spin_lock_irqsave(&sh.tx_lock, flags);
	for (i = 0; i < len; i++) {
		int timeout = 50000;
		while (!(readl(sh.base + BTIF_LSR) & BTIF_LSR_THRE)) {
			if (--timeout <= 0) {
				spin_unlock_irqrestore(&sh.tx_lock, flags);
				pr_warn_ratelimited("[BTIF-SHIM] TX FIFO timeout at %u/%u\n", i, len);
				return i ? (INT32)i : -ETIMEDOUT;
			}
			udelay(1);
		}
		writel(buf[i], sh.base + BTIF_THR);
	}
	spin_unlock_irqrestore(&sh.tx_lock, flags);
	return (INT32)len;
}

INT32 mtk_wcn_btif_rx_cb_register(ULONG id, MTK_WCN_BTIF_RX_CB cb)
{
	WRITE_ONCE(sh.rx_cb, cb);
	return 0;
}

INT32 mtk_wcn_btif_wakeup_consys(ULONG id)
{
	if (!sh.base)
		return -ENODEV;
	writel(1, sh.base + BTIF_WAK);
	udelay(100);
	writel(0, sh.base + BTIF_WAK);
	return 0;
}

INT32 mtk_wcn_btif_dpidle_ctrl(ULONG id, enum _ENUM_BTIF_DPIDLE_ en) { return 0; }
INT32 mtk_wcn_btif_loopback_ctrl(ULONG id, enum _ENUM_BTIF_LPBK_MODE_ en) { return 0; }
INT32 mtk_wcn_btif_dbg_ctrl(ULONG id, enum _ENUM_BTIF_DBG_ID_ flag) { return 0; }
MTK_WCN_BOOL mtk_wcn_btif_parser_wmt_evt(ULONG id, const PUINT8 str, UINT32 len) { return 0; }
INT32 mtk_btif_exp_rx_has_pending_data(ULONG id)
{
	return (sh.base && (readl(sh.base + BTIF_LSR) & BTIF_LSR_DR)) ? 1 : 0;
}
INT32 mtk_btif_exp_tx_has_pending_data(ULONG id)
{
	return (sh.base && !(readl(sh.base + BTIF_LSR) & BTIF_LSR_TEMT)) ? 1 : 0;
}
struct task_struct *mtk_btif_exp_rx_thread_get(ULONG id) { return sh.rxd; }

void btif_shim_exit(void)
{
	mtk_wcn_btif_close(BTIF_ID);
	if (sh.rxd) {
		kthread_stop(sh.rxd);
		sh.rxd = NULL;
	}
	if (sh.hw_inited) {
		free_irq(sh.irq, NULL);
		iounmap(sh.base);
		sh.base = NULL;
		clk_disable_unprepare(sh.clk);
		clk_put(sh.clk);
		sh.clk = NULL;
		sh.hw_inited = false;
	}
}
