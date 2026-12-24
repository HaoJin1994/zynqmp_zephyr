/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>
#include <string.h>

#define DMA_NODE                DT_NODELABEL(axi_dma_0)
#define AXIDMA_TX_CHANNEL       0U
#define AXIDMA_RX_CHANNEL       1U
#define AXIDMA_MAX_BUF_SIZE     131072U
#define AXIDMA_BATCH_DESCRIPTORS 16U
#define AXIDMA_TIMEOUT_MS       2000

static uint8_t tx_buf[AXIDMA_MAX_BUF_SIZE] __aligned(64);
static uint8_t rx_buf[AXIDMA_MAX_BUF_SIZE] __aligned(64);

static K_SEM_DEFINE(tx_done, 0, AXIDMA_BATCH_DESCRIPTORS);
static K_SEM_DEFINE(rx_done, 0, AXIDMA_BATCH_DESCRIPTORS);
static volatile int tx_error;
static volatile int rx_error;

static void reset_transfer_status(void)
{
	k_sem_reset(&tx_done);
	k_sem_reset(&rx_done);
	tx_error = 0;
	rx_error = 0;
}

static void dma_cb(const struct device *dev, void *user_data,
		   uint32_t channel, int status)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (channel == AXIDMA_TX_CHANNEL) {
		if (status < 0 && tx_error == 0) {
			tx_error = status;
		}
		k_sem_give(&tx_done);
	} else {
		if (status < 0 && rx_error == 0) {
			rx_error = status;
		}
		k_sem_give(&rx_done);
	}
}

static int config_rx(const struct device *dma, uint32_t size)
{
	struct dma_block_config block = {
		.block_size = size,
		.dest_address = (uintptr_t)rx_buf,
		.source_addr_adj = DMA_ADDR_ADJ_NO_CHANGE,
		.dest_addr_adj = DMA_ADDR_ADJ_INCREMENT,
	};

	struct dma_config cfg = {
		.channel_direction = PERIPHERAL_TO_MEMORY,
		.source_data_size = 1,
		.dest_data_size = 1,
		.source_burst_length = 16,
		.dest_burst_length = 16,
		.block_count = 1,
		.head_block = &block,
		.dma_callback = dma_cb,
		.user_data = NULL,
		.linked_channel = 0,
	};

	return dma_config(dma, AXIDMA_RX_CHANNEL, &cfg);
}

static int config_tx(const struct device *dma, uint32_t size)
{
	struct dma_block_config block = {
		.block_size = size,
		.source_address = (uintptr_t)tx_buf,
		.source_addr_adj = DMA_ADDR_ADJ_INCREMENT,
		.dest_addr_adj = DMA_ADDR_ADJ_NO_CHANGE,
	};

	struct dma_config cfg = {
		.channel_direction = MEMORY_TO_PERIPHERAL,
		.source_data_size = 1,
		.dest_data_size = 1,
		.source_burst_length = 16,
		.dest_burst_length = 16,
		.block_count = 1,
		.head_block = &block,
		.dma_callback = dma_cb,
		.user_data = NULL,
		.linked_channel = 0,
	};

	return dma_config(dma, AXIDMA_TX_CHANNEL, &cfg);
}

static void fill_tx_buffer(uint32_t size, uint32_t seed)
{
	for (uint32_t i = 0U; i < size; i++) {
		tx_buf[i] = (uint8_t)((i * 131U + seed * 37U) & 0xffU);
	}
}

static int wait_completions(const struct shell *shell, struct k_sem *sem,
			    volatile int *error, uint32_t count,
			    const char *name)
{
	for (uint32_t i = 0U; i < count; i++) {
		int ret = k_sem_take(sem, K_MSEC(AXIDMA_TIMEOUT_MS));

		if (ret != 0) {
			shell_error(shell, "%s wait timeout (%u/%u)",
				    name, i + 1U, count);
			return -ETIMEDOUT;
		}
	}

	if (*error != 0) {
		shell_error(shell, "%s transfer failed: %d", name, *error);
		return *error;
	}

	return 0;
}

static const struct device *get_dma_device(const struct shell *shell)
{
	const struct device *dma = DEVICE_DT_GET(DMA_NODE);

	if (!device_is_ready(dma)) {
		shell_error(shell, "AXI DMA device %s is not ready", dma->name);
		return NULL;
	}

	return dma;
}

static int parse_bs_times(const struct shell *shell, size_t argc, char **argv,
			  uint32_t *bs, uint32_t *times)
{
	unsigned long val;
	int err = 0;

	if (argc != 3U) {
		shell_error(shell, "invalid argument count, see: axidma help");
		return -EINVAL;
	}

	val = shell_strtoul(argv[1], 0, &err);
	if (err != 0) {
		shell_error(shell, "invalid BS: %s", argv[1]);
		return -EINVAL;
	}

	if (val == 0U || val > AXIDMA_MAX_BUF_SIZE || (val % 64U) != 0U) {
		shell_error(shell,
			    "BS must be 64-byte aligned, 64..%u bytes",
			    AXIDMA_MAX_BUF_SIZE);
		return -EINVAL;
	}

	*bs = (uint32_t)val;

	err = 0;
	val = shell_strtoul(argv[2], 0, &err);
	if (err != 0 || val == 0U || val > UINT32_MAX) {
		shell_error(shell, "invalid TIMES: %s", argv[2]);
		return -EINVAL;
	}

	*times = (uint32_t)val;
	return 0;
}

static int transfer_once(const struct shell *shell, const struct device *dma,
			 uint32_t size, uint32_t seed, bool *matched)
{
	int ret;

	reset_transfer_status();
	fill_tx_buffer(size, seed);
	memset(rx_buf, 0, size);

	ret = config_rx(dma, size);
	if (ret != 0) {
		return ret;
	}

	ret = config_tx(dma, size);
	if (ret != 0) {
		return ret;
	}

	ret = dma_start(dma, AXIDMA_RX_CHANNEL);
	if (ret != 0) {
		return ret;
	}

	ret = dma_start(dma, AXIDMA_TX_CHANNEL);
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	ret = wait_completions(shell, &rx_done, &rx_error, 1U, "RX");
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_TX_CHANNEL);
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	ret = wait_completions(shell, &tx_done, &tx_error, 1U, "TX");
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_TX_CHANNEL);
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	*matched = (memcmp(tx_buf, rx_buf, size) == 0);
	return 0;
}

static struct dma_block_config batch_rx_blocks[AXIDMA_BATCH_DESCRIPTORS];
static struct dma_block_config batch_tx_blocks[AXIDMA_BATCH_DESCRIPTORS];

static int config_batch(const struct device *dma, uint32_t size, uint32_t count)
{
	struct dma_config rx_cfg;
	struct dma_config tx_cfg;
	int ret;

	for (uint32_t i = 0U; i < count; i++) {
		batch_rx_blocks[i] = (struct dma_block_config){
			.block_size = size,
			.dest_address = (uintptr_t)rx_buf,
			.source_addr_adj = DMA_ADDR_ADJ_NO_CHANGE,
			.dest_addr_adj = DMA_ADDR_ADJ_INCREMENT,
			.next_block = (i + 1U < count) ? &batch_rx_blocks[i + 1U] : NULL,
		};

		batch_tx_blocks[i] = (struct dma_block_config){
			.block_size = size,
			.source_address = (uintptr_t)tx_buf,
			.source_addr_adj = DMA_ADDR_ADJ_INCREMENT,
			.dest_addr_adj = DMA_ADDR_ADJ_NO_CHANGE,
			.next_block = (i + 1U < count) ? &batch_tx_blocks[i + 1U] : NULL,
		};
	}

	rx_cfg = (struct dma_config){
		.channel_direction = PERIPHERAL_TO_MEMORY,
		.source_data_size = 1,
		.dest_data_size = 1,
		.source_burst_length = 16,
		.dest_burst_length = 16,
		.block_count = count,
		.head_block = &batch_rx_blocks[0],
		.dma_callback = dma_cb,
		.user_data = NULL,
		.linked_channel = 0,
	};

	ret = dma_config(dma, AXIDMA_RX_CHANNEL, &rx_cfg);
	if (ret != 0) {
		return ret;
	}

	tx_cfg = (struct dma_config){
		.channel_direction = MEMORY_TO_PERIPHERAL,
		.source_data_size = 1,
		.dest_data_size = 1,
		.source_burst_length = 16,
		.dest_burst_length = 16,
		.block_count = count,
		.head_block = &batch_tx_blocks[0],
		.dma_callback = dma_cb,
		.user_data = NULL,
		.linked_channel = 0,
	};

	return dma_config(dma, AXIDMA_TX_CHANNEL, &tx_cfg);
}

static int transfer_batch(const struct shell *shell, const struct device *dma,
			  uint32_t size, uint32_t count)
{
	int ret;

	reset_transfer_status();

	ret = config_batch(dma, size, count);
	if (ret != 0) {
		return ret;
	}

	ret = dma_start(dma, AXIDMA_RX_CHANNEL);
	if (ret != 0) {
		return ret;
	}

	ret = dma_start(dma, AXIDMA_TX_CHANNEL);
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	ret = wait_completions(shell, &rx_done, &rx_error, count, "RX");
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_TX_CHANNEL);
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	/* TX callback is only issued for the EOF descriptor of the chain. */
	ret = wait_completions(shell, &tx_done, &tx_error, 1U, "TX");
	if (ret != 0) {
		(void)dma_stop(dma, AXIDMA_TX_CHANNEL);
		(void)dma_stop(dma, AXIDMA_RX_CHANNEL);
		return ret;
	}

	return 0;
}

static int cmd_speed_test(const struct shell *shell, size_t argc, char **argv)
{
	uint32_t bs;
	uint32_t times;
	uint32_t remaining;
	uint64_t total = 0U;
	int64_t start_ms;
	int64_t elapsed_ms;
	uint64_t bytes_per_sec;
	uint64_t kbps;
	uint64_t mbps;

	if (parse_bs_times(shell, argc, argv, &bs, &times) != 0) {
		return -EINVAL;
	}

	const struct device *dma = get_dma_device(shell);

	if (dma == NULL) {
		return -ENODEV;
	}

	fill_tx_buffer(bs, 0U);

	start_ms = k_uptime_get();
	remaining = times;

	while (remaining > 0U) {
		uint32_t batch = MIN(remaining, AXIDMA_BATCH_DESCRIPTORS);
		int ret = transfer_batch(shell, dma, bs, batch);

		if (ret != 0) {
			return ret;
		}

		total += (uint64_t)bs * batch;
		remaining -= batch;
	}

	elapsed_ms = k_uptime_get() - start_ms;
	if (elapsed_ms <= 0) {
		elapsed_ms = 1;
	}

	bytes_per_sec = (total * 1000U) / (uint64_t)elapsed_ms;
	kbps = bytes_per_sec / 1024U;
	mbps = bytes_per_sec / (1024U * 1024U);

	shell_print(shell,
		    "speed_test: BS=%u, TIMES=%u, total=%llu bytes, "
		    "time=%lld ms, speed=%llu B/s (%llu KB/s, %llu MB/s)",
		    bs, times, (unsigned long long)total,
		    (long long)elapsed_ms, (unsigned long long)bytes_per_sec,
		    (unsigned long long)kbps, (unsigned long long)mbps);
	return 0;
}

static int cmd_validate_data(const struct shell *shell, size_t argc, char **argv)
{
	uint32_t bs;
	uint32_t times;
	uint32_t passed = 0U;
	uint32_t failed = 0U;
	bool matched;

	if (parse_bs_times(shell, argc, argv, &bs, &times) != 0) {
		return -EINVAL;
	}

	const struct device *dma = get_dma_device(shell);

	if (dma == NULL) {
		return -ENODEV;
	}

	for (uint32_t i = 0U; i < times; i++) {
		uint8_t pattern = (uint8_t)(i & 0xffU);
		int ret = transfer_once(shell, dma, bs, pattern, &matched);

		if (ret != 0) {
			failed++;
			continue;
		}

		if (matched) {
			passed++;
			shell_print(shell, "validate %u/%u: PASS (pattern=0x%02x)",
				    i + 1U, times, pattern);
		} else {
			failed++;
			shell_error(shell, "validate %u/%u: FAIL (pattern=0x%02x)",
				    i + 1U, times, pattern);
		}
	}

	shell_print(shell,
		    "validate_data: BS=%u, TIMES=%u, passed=%u, failed=%u",
		    bs, times, passed, failed);
	return failed == 0U ? 0 : -EIO;
}

static int cmd_help(const struct shell *shell, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(shell,
		    "Usage:\n"
		    "  axidma speed_test <BS> <TIMES>\n"
		    "  axidma validate_data <BS> <TIMES>\n"
		    "  axidma help\n"
		    "\n"
		    "BS:     transfer size in bytes, 64-byte aligned, 64..%u\n"
		    "TIMES:  loop count\n"
		    "\n"
		    "speed_test submits descriptors in batches of %u and does "
		    "not verify data.\n"
		    "Use validate_data to verify loopback data.\n"
		    "\n"
		    "Examples:\n"
		    "  axidma speed_test 32768 1000\n"
		    "  axidma validate_data 256 10\n",
		    AXIDMA_MAX_BUF_SIZE, AXIDMA_BATCH_DESCRIPTORS);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(axidma_sub,
	SHELL_CMD_ARG(speed_test, NULL,
		      "Run loopback speed test: axidma speed_test <BS> <TIMES>",
		      cmd_speed_test, 3, 0),
	SHELL_CMD_ARG(validate_data, NULL,
		      "Validate loopback data: axidma validate_data <BS> <TIMES>",
		      cmd_validate_data, 3, 0),
	SHELL_CMD_ARG(help, NULL,
		      "Show AXI DMA shell usage",
		      cmd_help, 1, 0),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(axidma, &axidma_sub, "AXI DMA loopback commands", NULL);
