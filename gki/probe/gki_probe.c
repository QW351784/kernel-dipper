// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal external module used by the Mi8 7.4 GKI-style module ABI probe.
 * It deliberately exercises only the module loader and printk exports so that
 * CI can verify MODVERSIONS (__versions), vermagic, module signing and BTF.
 */
#include <linux/init.h>
#include <linux/module.h>

static int __init gki_probe_init(void)
{
	pr_info("gki_probe: Mi8 7.4 GKI-style module ABI probe loaded\n");
	return 0;
}

static void __exit gki_probe_exit(void)
{
	pr_info("gki_probe: unloaded\n");
}

module_init(gki_probe_init);
module_exit(gki_probe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Xiaomi Mi 8 7.4 GKI-style module ABI probe");
MODULE_VERSION("r48");
