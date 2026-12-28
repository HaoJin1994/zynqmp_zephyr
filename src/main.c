/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

int main(void)
{
	printk("\n*** ZCU106 Sample App version: %s ***\n",
	       CONFIG_MCUBOOT_IMGTOOL_SIGN_VERSION);
	printk("AXI DMA shell demo is ready.\n");
	printk("Type 'axidma help' for available commands.\n");
	return 0;
}
