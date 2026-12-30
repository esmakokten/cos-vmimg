// SPDX-License-Identifier: GPL-2.0
/*
 * mdsctl -- turns this guest kernel's own buffer clearing (VERW on every return to user mode:
 * the MDS, TAA and MMIO mitigation) on or off, so one boot measures system calls both ways.
 *   insmod mdsctl.ko on=0; rmmod mdsctl
 */
#include <linux/module.h>
#include <linux/jump_label.h>
#include <asm/nospec-branch.h>

static int on = 1;
module_param(on, int, 0444);

static int __init
mdsctl_init(void)
{
	int was = static_key_enabled(&mds_user_clear);

	if (on) static_branch_enable(&mds_user_clear);
	else static_branch_disable(&mds_user_clear);
	pr_info("mdsctl: VERW on return to user: was %d, now %d\n", was, static_key_enabled(&mds_user_clear));

	return 0;
}

static void __exit
mdsctl_exit(void)
{
}

module_init(mdsctl_init);
module_exit(mdsctl_exit);
MODULE_LICENSE("GPL");
