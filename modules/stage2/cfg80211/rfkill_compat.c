// SPDX-License-Identifier: GPL-2.0
/*
 * BF61 GKI: cfg80211's optional rfkill integration.  The GKI image exports
 * the rfkill API from a separate protected module; an unsigned vendor
 * cfg80211.ko may not import those protected symbols.  These local, non-
 * exported stubs keep cfg80211 self-contained.  Android's airplane-mode
 * policy is handled by the framework, not by this optional knob.
 */
#include <linux/module.h>
#include <linux/rfkill.h>

struct rfkill *rfkill_alloc(const char *name, struct device *parent,
			    const enum rfkill_type type,
			    const struct rfkill_ops *ops, void *ops_data)
{
	return NULL;
}

int rfkill_register(struct rfkill *rfkill)
{
	return 0;
}

void rfkill_unregister(struct rfkill *rfkill)
{
}

void rfkill_destroy(struct rfkill *rfkill)
{
}

bool rfkill_blocked(struct rfkill *rfkill)
{
	return false;
}

bool rfkill_set_hw_state_reason(struct rfkill *rfkill,
				bool blocked, unsigned long reason)
{
	return false;
}

void rfkill_resume_polling(struct rfkill *rfkill)
{
}
