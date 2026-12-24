/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>
#include <zephyr/arch/arm64/arm_mmu.h>

#define DMA_NODE DT_NODELABEL(axi_dma_0)
#define GEM_NODE DT_NODELABEL(gem3)
#define QSPI_NODE DT_NODELABEL(qspi)

#define PL_MMIO_ATTRS \
	(MT_DEVICE_nGnRnE | MT_P_RW_U_NA | MT_DEFAULT_SECURE_STATE)

#define MMIO_DT_REGION(node_id) \
	MMU_REGION_DT_FLAT_ENTRY(node_id, PL_MMIO_ATTRS)

#define GEM_MMIO_REGIONS(node_id) \
	MMU_REGION_FLAT_ENTRY("xlnx_gem", \
			      DT_REG_ADDR_BY_IDX(node_id, 0), \
			      DT_REG_SIZE_BY_IDX(node_id, 0), \
			      PL_MMIO_ATTRS), \
	MMU_REGION_FLAT_ENTRY("xlnx_gem_clk", \
			      DT_REG_ADDR_BY_IDX(node_id, 1), \
			      DT_REG_SIZE_BY_IDX(node_id, 1), \
			      PL_MMIO_ATTRS),

static const struct arm_mmu_region extra_mmu_regions[] = {
	MMIO_DT_REGION(DMA_NODE)
	DT_FOREACH_STATUS_OKAY(cdns_i2c, MMIO_DT_REGION)
	GEM_MMIO_REGIONS(GEM_NODE)
	MMIO_DT_REGION(QSPI_NODE)
};

const struct arm_mmu_config mmu_config = {
	.num_regions = ARRAY_SIZE(extra_mmu_regions),
	.mmu_regions = extra_mmu_regions,
};
