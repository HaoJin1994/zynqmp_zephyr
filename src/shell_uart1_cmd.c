/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/ring_buffer.h>
#include <stdio.h>

#define UART1_DEV DEVICE_DT_GET(DT_NODELABEL(uart1))
#define UART1_RECV_POLL_MS 10
#define SHELL_CTRL_C 0x03

RING_BUF_DECLARE(uart1_ringbuf, 256);

static volatile bool uart1_recv_active;
static struct k_thread uart1_recv_thread;
static K_THREAD_STACK_DEFINE(uart1_recv_stack, 2048);

static void uart1_callback(const struct device *dev, void *user_data)
{
	uint8_t buf[32];
	int recv_len = 0;

	uart_irq_update(dev);
	if (!uart_irq_rx_ready(dev)) {
		return;
	}

	while (recv_len < sizeof(buf) &&
	       uart_fifo_read(dev, &buf[recv_len], 1) == 1) {
		recv_len++;
	}

	if (recv_len > 0) {
		/* ring_buf_put 是线程和中断安全的 */
		ring_buf_put(&uart1_ringbuf, buf, recv_len);
	}
}

static void uart1_recv_thread_fn(void *p1, void *p2, void *p3)
{
	const struct shell *sh = p1;
	uint8_t buf[64];
	char hex[sizeof(buf) * 3 + 1];
	uint32_t len;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (uart1_recv_active) {
		while ((len = ring_buf_get(&uart1_ringbuf, buf, sizeof(buf))) > 0) {
			uint32_t pos = 0;

			for (uint32_t i = 0; i < len; i++) {
				pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02x ", buf[i]);
			}
			shell_print(sh, "Received %d bytes: %s", len, hex);
		}
		k_sleep(K_MSEC(UART1_RECV_POLL_MS));
	}
}

static void uart1_recv_bypass_cb(const struct shell *sh, uint8_t *data, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (data[i] == SHELL_CTRL_C) {
			uart1_recv_active = false;
			k_thread_join(&uart1_recv_thread, K_FOREVER);
			shell_print(sh, "UART1 recv stopped");
			shell_set_bypass(sh, NULL);
			return;
		}
	}
}

static int cmd_uart1_init(const struct shell *sh, size_t argc, char **argv)
{
	static bool initialized;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	if (initialized) {
		shell_print(sh, "UART1 already initialized");
		return 0;
	}

	if (!device_is_ready(UART1_DEV)) {
		shell_error(sh, "UART1 device is not ready");
		return -ENODEV;
	}

	ring_buf_reset(&uart1_ringbuf);
	uart_irq_callback_user_data_set(UART1_DEV, uart1_callback, NULL);
	uart_irq_rx_enable(UART1_DEV);

	initialized = true;
	shell_print(sh, "UART1 initialized");
	return 0;
}

static int cmd_uart1_send(const struct shell *sh, size_t argc, char **argv)
{
	if (argc < 2) {
		shell_print(sh, "Usage: uart1 send <string>");
		return -EINVAL;
	}

	if (!device_is_ready(UART1_DEV)) {
		shell_error(sh, "UART1 device is not ready");
		return -ENODEV;
	}

	for (int i = 0; argv[1][i] != '\0'; i++) {
		uart_poll_out(UART1_DEV, argv[1][i]);
	}
	uart_poll_out(UART1_DEV, '\r');
	uart_poll_out(UART1_DEV, '\n');

	shell_print(sh, "Sent: %s", argv[1]);
	return 0;
}

static int cmd_uart1_recv(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	if (uart1_recv_active) {
		shell_print(sh, "UART1 recv already running");
		return 0;
	}

	if (!device_is_ready(UART1_DEV)) {
		shell_error(sh, "UART1 device is not ready");
		return -ENODEV;
	}

	uart1_recv_active = true;
	k_thread_create(&uart1_recv_thread, uart1_recv_stack,
			K_THREAD_STACK_SIZEOF(uart1_recv_stack),
			uart1_recv_thread_fn, (void *)sh, NULL, NULL,
			5, 0, K_NO_WAIT);

	shell_print(sh, "UART1 recv started, press Ctrl+C to exit");
	shell_set_bypass(sh, uart1_recv_bypass_cb);//让命令临时接管 shell 的原始输入流，从而实现"持续运行、按特定按键（如 Ctrl+C）才退出"的交互命令。
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_uart1,
	SHELL_CMD(init, NULL, "initialize uart1", cmd_uart1_init),
	SHELL_CMD(send, NULL, "send data over uart1", cmd_uart1_send),
	SHELL_CMD(recv, NULL, "continuously print received uart1 data, Ctrl+C to exit", cmd_uart1_recv),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(uart1, &sub_uart1, "uart1 controller", NULL);
