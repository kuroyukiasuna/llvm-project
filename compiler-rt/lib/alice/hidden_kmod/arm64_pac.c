#include <linux/init.h>
#include <linux/module.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("ALICE");
MODULE_DESCRIPTION("ARM64 PAC Key Reader Module. Hoshimi Inc.");

static int __init pac_init(void) {
    pr_info("PAC: Loading module...\n");
    return 0;
}

static void __exit pac_exit(void) {
    pr_info("PAC: Unloading module.\n");
}

module_init(pac_init);
module_exit(pac_exit);