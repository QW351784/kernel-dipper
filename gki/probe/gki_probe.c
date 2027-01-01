// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal external module used by the Mi8 7.4 GKI-style module ABI probe.
 *
 * It deliberately takes references to all three official android17-6.18 GKI
 * base symbols (module_layout is added automatically by modpost) so that CI can
 * verify MODVERSIONS (__versions) CRC resolution for the whole base surface, in
 * addition to vermagic, module signing and module BTF.
 *
 * The utf8data structs below mirror fs/unicode/utf8n.h so the external module
 * gets the same DWARF type graph that GENDWARFKSYMS uses for utf8_data_table.
 */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/sched/task.h>

struct utf8data {
	unsigned int maxage;
	unsigned int offset;
};

struct utf8data_table {
	const unsigned int *utf8agetab;
	int utf8agetab_size;

	const struct utf8data *utf8nfdicfdata;
	int utf8nfdicfdata_size;

	const struct utf8data *utf8nfdidata;
	int utf8nfdidata_size;

	const unsigned char *utf8data;
};

extern const struct utf8data_table utf8_data_table;

/* Keep the resolved addresses alive so the compiler cannot discard them. */
static void *gki_base_refs[2];

static int __init gki_probe_init(void)
{
	gki_base_refs[0] = (void *)__put_task_struct;
	gki_base_refs[1] = (void *)&utf8_data_table;
	pr_info("gki_probe: Mi8 7.4 GKI-style module ABI probe loaded (base refs %px %px)\n",
		gki_base_refs[0], gki_base_refs[1]);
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
MODULE_VERSION("r50");
