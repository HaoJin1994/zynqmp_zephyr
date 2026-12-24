/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/sys/util.h>
#include <string.h>
#include <errno.h>

#define NETTEST_MAX_PAYLOAD 1024U

/* Throughput test defaults */
#define NETTEST_SPEED_PAYLOAD	1460U
#define NETTEST_SPEED_DURATION_MS	5000U
#define NETTEST_SPEED_REPORT_MS		1000U

static uint8_t nettest_payload[NETTEST_MAX_PAYLOAD];

static void fill_payload(uint32_t len, uint8_t seed)
{
	for (uint32_t i = 0U; i < len; i++) {
		nettest_payload[i] = (uint8_t)((i + seed) & 0xffU);
	}
}

static void print_payload(const struct shell *shell, const uint8_t *buf,
			  uint32_t len)
{
	uint32_t show = MIN(len, 32U);

	shell_print(shell, "data:");
	for (uint32_t i = 0U; i < show; i++) {
		if ((i % 16U) == 0U) {
			shell_print(shell, "%04x:", i);
		}
		shell_print(shell, " %02x", buf[i]);
	}
	if (len > show) {
		shell_print(shell, "... (%u bytes total)", len);
	}
}

static int set_recv_timeout(int sock, uint32_t timeout_ms)
{
	struct timeval tv = {
		.tv_sec = timeout_ms / 1000U,
		.tv_usec = (timeout_ms % 1000U) * 1000U,
	};

	return setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

static int parse_ipv4(const struct shell *shell, const char *str,
		      struct in_addr *addr)
{
	if (inet_pton(AF_INET, str, addr) != 1) {
		shell_error(shell, "invalid IPv4 address: %s", str);
		return -EINVAL;
	}

	return 0;
}

static int parse_port_len(const struct shell *shell, const char *port_str,
			  const char *len_str, uint16_t *port, uint32_t *len)
{
	unsigned long val;
	int err = 0;

	val = shell_strtoul(port_str, 0, &err);
	if (err != 0 || val == 0U || val > UINT16_MAX) {
		shell_error(shell, "invalid port: %s", port_str);
		return -EINVAL;
	}
	*port = (uint16_t)val;

	err = 0;
	val = shell_strtoul(len_str, 0, &err);
	if (err != 0 || val == 0U || val > NETTEST_MAX_PAYLOAD) {
		shell_error(shell, "invalid length: %s (max %u)",
			    len_str, NETTEST_MAX_PAYLOAD);
		return -EINVAL;
	}
	*len = (uint32_t)val;

	return 0;
}

static int cmd_status(const struct shell *shell, size_t argc, char **argv)
{
	struct net_if *iface = net_if_get_default();
	struct in_addr *addr;
	char ip_str[INET_ADDRSTRLEN];

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	if (iface == NULL) {
		shell_error(shell, "no default network interface");
		return -ENODEV;
	}

	addr = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);

	shell_print(shell, "interface: %p", iface);
	shell_print(shell, "link: %s", net_if_is_up(iface) ? "up" : "down");

	if (addr != NULL && inet_ntop(AF_INET, addr, ip_str, sizeof(ip_str)) != NULL) {
		shell_print(shell, "ipv4: %s", ip_str);
	} else {
		shell_print(shell, "ipv4: not configured");
	}

	return 0;
}

static int cmd_udp_send(const struct shell *shell, size_t argc, char **argv)
{
	struct sockaddr_in target = {0};
	struct in_addr addr;
	uint16_t port;
	uint32_t len;
	ssize_t sent;
	int sock;
	int ret;

	if (argc != 4U) {
		shell_error(shell, "usage: nettest udp send <ip> <port> <len>");
		return -EINVAL;
	}

	ret = parse_ipv4(shell, argv[1], &addr);
	if (ret != 0) {
		return ret;
	}

	ret = parse_port_len(shell, argv[2], argv[3], &port, &len);
	if (ret != 0) {
		return ret;
	}

	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	target.sin_family = AF_INET;
	target.sin_port = htons(port);
	target.sin_addr = addr;

	fill_payload(len, 0U);

	sent = sendto(sock, nettest_payload, len, 0,
		      (struct sockaddr *)&target, sizeof(target));
	if (sent < 0) {
		shell_error(shell, "sendto failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	shell_print(shell, "udp send: %zd bytes to %s:%u",
		    sent, argv[1], port);
	(void)close(sock);
	return 0;
}

static int cmd_udp_recv(const struct shell *shell, size_t argc, char **argv)
{
	struct sockaddr_in local = {0};
	struct sockaddr_in from = {0};
	socklen_t from_len = sizeof(from);
	char from_str[INET_ADDRSTRLEN];
	uint16_t port;
	uint32_t timeout_ms;
	uint32_t len = NETTEST_MAX_PAYLOAD;
	unsigned long val;
	int err = 0;
	ssize_t received;
	int sock;
	int ret;

	if (argc < 3U || argc > 4U) {
		shell_error(shell,
			    "usage: nettest udp recv <port> <timeout_ms> [len]");
		return -EINVAL;
	}

	val = shell_strtoul(argv[1], 0, &err);
	if (err != 0 || val == 0U || val > UINT16_MAX) {
		shell_error(shell, "invalid port: %s", argv[1]);
		return -EINVAL;
	}
	port = (uint16_t)val;

	err = 0;
	val = shell_strtoul(argv[2], 0, &err);
	if (err != 0 || val == 0U || val > UINT32_MAX) {
		shell_error(shell, "invalid timeout: %s", argv[2]);
		return -EINVAL;
	}
	timeout_ms = (uint32_t)val;

	if (argc == 4U) {
		err = 0;
		val = shell_strtoul(argv[3], 0, &err);
		if (err != 0 || val == 0U || val > NETTEST_MAX_PAYLOAD) {
			shell_error(shell, "invalid length: %s", argv[3]);
			return -EINVAL;
		}
		len = (uint32_t)val;
	}

	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	ret = set_recv_timeout(sock, timeout_ms);
	if (ret != 0) {
		(void)close(sock);
		return ret;
	}

	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr.s_addr = htonl(INADDR_ANY);

	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		shell_error(shell, "bind failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	received = recvfrom(sock, nettest_payload, len, 0,
			    (struct sockaddr *)&from, &from_len);
	if (received < 0) {
		shell_error(shell, "recvfrom failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	(void)inet_ntop(AF_INET, &from.sin_addr, from_str, sizeof(from_str));
	shell_print(shell, "udp recv: %zd bytes from %s:%u",
		    received, from_str, ntohs(from.sin_port));
	print_payload(shell, nettest_payload, (size_t)received);

	(void)close(sock);
	return 0;
}

static int cmd_tcp_send(const struct shell *shell, size_t argc, char **argv)
{
	struct sockaddr_in target = {0};
	struct in_addr addr;
	uint16_t port;
	uint32_t len;
	size_t offset = 0U;
	ssize_t sent;
	int sock;
	int ret;

	if (argc != 4U) {
		shell_error(shell, "usage: nettest tcp send <ip> <port> <len>");
		return -EINVAL;
	}

	ret = parse_ipv4(shell, argv[1], &addr);
	if (ret != 0) {
		return ret;
	}

	ret = parse_port_len(shell, argv[2], argv[3], &port, &len);
	if (ret != 0) {
		return ret;
	}

	sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	target.sin_family = AF_INET;
	target.sin_port = htons(port);
	target.sin_addr = addr;

	if (connect(sock, (struct sockaddr *)&target, sizeof(target)) < 0) {
		shell_error(shell, "connect failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	fill_payload(len, 1U);

	while (offset < len) {
		sent = send(sock, nettest_payload + offset, len - offset, 0);
		if (sent < 0) {
			shell_error(shell, "send failed: %d", errno);
			(void)close(sock);
			return -errno;
		}
		offset += (size_t)sent;
	}

	shell_print(shell, "tcp send: %u bytes to %s:%u", len, argv[1], port);
	(void)close(sock);
	return 0;
}

static int cmd_tcp_recv(const struct shell *shell, size_t argc, char **argv)
{
	struct sockaddr_in local = {0};
	struct sockaddr_in from = {0};
	socklen_t from_len = sizeof(from);
	char from_str[INET_ADDRSTRLEN];
	uint16_t port;
	uint32_t timeout_ms;
	unsigned long val;
	int err = 0;
	int opt = 1;
	ssize_t received;
	int sock;
	int client;
	int ret;

	if (argc != 3U) {
		shell_error(shell, "usage: nettest tcp recv <port> <timeout_ms>");
		return -EINVAL;
	}

	val = shell_strtoul(argv[1], 0, &err);
	if (err != 0 || val == 0U || val > UINT16_MAX) {
		shell_error(shell, "invalid port: %s", argv[1]);
		return -EINVAL;
	}
	port = (uint16_t)val;

	err = 0;
	val = shell_strtoul(argv[2], 0, &err);
	if (err != 0 || val == 0U || val > UINT32_MAX) {
		shell_error(shell, "invalid timeout: %s", argv[2]);
		return -EINVAL;
	}
	timeout_ms = (uint32_t)val;

	sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	ret = setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	if (ret < 0) {
		shell_error(shell, "setsockopt failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	ret = set_recv_timeout(sock, timeout_ms);
	if (ret != 0) {
		(void)close(sock);
		return ret;
	}

	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr.s_addr = htonl(INADDR_ANY);

	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		shell_error(shell, "bind failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	if (listen(sock, 1) < 0) {
		shell_error(shell, "listen failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	client = accept(sock, (struct sockaddr *)&from, &from_len);
	if (client < 0) {
		shell_error(shell, "accept failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	ret = set_recv_timeout(client, timeout_ms);
	if (ret != 0) {
		(void)close(client);
		(void)close(sock);
		return ret;
	}

	received = recv(client, nettest_payload, NETTEST_MAX_PAYLOAD, 0);
	if (received < 0) {
		shell_error(shell, "recv failed: %d", errno);
		(void)close(client);
		(void)close(sock);
		return -errno;
	}

	(void)inet_ntop(AF_INET, &from.sin_addr, from_str, sizeof(from_str));
	shell_print(shell, "tcp recv: %zd bytes from %s:%u",
		    received, from_str, ntohs(from.sin_port));
	print_payload(shell, nettest_payload, (size_t)received);

	(void)close(client);
	(void)close(sock);
	return 0;
}

static int parse_u32(const struct shell *shell, const char *str,
		     uint32_t min, uint32_t max, uint32_t *out)
{
	unsigned long val;
	int err = 0;

	val = shell_strtoul(str, 0, &err);
	if (err != 0 || val < min || val > max) {
		shell_error(shell, "invalid value: %s (range %u..%u)",
			    str, min, max);
		return -EINVAL;
	}

	*out = (uint32_t)val;
	return 0;
}

static uint32_t calc_kbps(uint64_t bytes, int64_t elapsed_ms)
{
	if (elapsed_ms <= 0) {
		elapsed_ms = 1;
	}

	/* bits per ms is equal to kbit per second */
	return (uint32_t)((bytes * 8U) / (uint64_t)elapsed_ms);
}

static void print_speed_result(const struct shell *shell, const char *tag,
			       uint64_t bytes, uint32_t packets,
			       int64_t elapsed_ms)
{
	uint32_t kbps = calc_kbps(bytes, elapsed_ms);

	shell_print(shell, "%s: %u packets, %llu bytes, %lld ms",
		    tag, packets, (unsigned long long)bytes,
		    (long long)elapsed_ms);
	shell_print(shell, "%s: %u.%03u Mbps (%u kbps)",
		    tag, kbps / 1000U, kbps % 1000U, kbps);
}

static void fill_speed_payload(uint8_t *buf, uint32_t len, uint32_t seq)
{
	if (len >= sizeof(uint32_t)) {
		uint32_t be_seq = htonl(seq);

		memcpy(buf, &be_seq, sizeof(be_seq));
	}

	for (uint32_t i = sizeof(uint32_t); i < len; i++) {
		buf[i] = (uint8_t)(i & 0xffU);
	}
}

static int cmd_udp_speed(const struct shell *shell, size_t argc, char **argv)
{
	static uint8_t speed_buf[NETTEST_SPEED_PAYLOAD];
	struct sockaddr_in target = {0};
	struct in_addr addr;
	uint32_t duration_ms = NETTEST_SPEED_DURATION_MS;
	uint32_t len = NETTEST_SPEED_PAYLOAD;
	uint64_t bytes = 0U;
	uint32_t packets = 0U;
	uint32_t seq = 0U;
	int64_t start;
	int64_t now;
	int64_t last_report;
	uint64_t last_bytes = 0U;
	uint32_t last_packets = 0U;
	uint16_t port;
	ssize_t sent;
	int sock;
	int ret;

	if (argc < 3U || argc > 5U) {
		shell_error(shell,
			    "usage: nettest udp speed <ip> <port> [len] [duration_ms]");
		return -EINVAL;
	}

	ret = parse_ipv4(shell, argv[1], &addr);
	if (ret != 0) {
		return ret;
	}

	{
		unsigned long p = shell_strtoul(argv[2], 0, &ret);

		if (ret != 0 || p == 0U || p > UINT16_MAX) {
			shell_error(shell, "invalid port: %s", argv[2]);
			return -EINVAL;
		}
		port = (uint16_t)p;
	}

	if (argc >= 4U) {
		ret = parse_u32(shell, argv[3], 1U, NETTEST_SPEED_PAYLOAD, &len);
		if (ret != 0) {
			return ret;
		}
	}

	if (argc >= 5U) {
		ret = parse_u32(shell, argv[4], 1U, 600000U, &duration_ms);
		if (ret != 0) {
			return ret;
		}
	}

	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	target.sin_family = AF_INET;
	target.sin_port = htons(port);
	target.sin_addr = addr;

	shell_print(shell, "udp speed start -> %s:%u, len=%u, duration=%u ms",
		    argv[1], port, len, duration_ms);

	start = k_uptime_get();
	last_report = start;

	while ((now = k_uptime_get()) - start < (int64_t)duration_ms) {
		fill_speed_payload(speed_buf, len, seq++);

		sent = sendto(sock, speed_buf, len, 0,
			      (struct sockaddr *)&target, sizeof(target));
		if (sent < 0) {
			shell_error(shell, "sendto failed: %d", errno);
			(void)close(sock);
			return -errno;
		}

		bytes += (uint64_t)sent;
		packets++;

		if (now - last_report >= NETTEST_SPEED_REPORT_MS) {
			uint32_t kbps = calc_kbps(bytes - last_bytes,
						  now - last_report);

			shell_print(shell, "udp tx: %u.%03u Mbps",
				    kbps / 1000U, kbps % 1000U);
			last_report = now;
			last_bytes = bytes;
			last_packets = packets;
		}
	}

	(void)last_packets;
	print_speed_result(shell, "udp speed tx", bytes, packets,
			   k_uptime_get() - start);
	(void)close(sock);
	return 0;
}

static int cmd_udp_sink(const struct shell *shell, size_t argc, char **argv)
{
	static uint8_t speed_buf[NETTEST_SPEED_PAYLOAD];
	struct sockaddr_in local = {0};
	struct sockaddr_in from = {0};
	socklen_t from_len = sizeof(from);
	uint32_t duration_ms = NETTEST_SPEED_DURATION_MS;
	uint32_t expected_seq = 0U;
	uint32_t lost = 0U;
	uint32_t packets = 0U;
	uint64_t bytes = 0U;
	int64_t start;
	int64_t now;
	int64_t last_report;
	uint64_t last_bytes = 0U;
	uint16_t port;
	ssize_t received;
	int sock;
	int ret;
	int err = 0;
	unsigned long val;

	if (argc < 2U || argc > 3U) {
		shell_error(shell, "usage: nettest udp sink <port> [duration_ms]");
		return -EINVAL;
	}

	val = shell_strtoul(argv[1], 0, &err);
	if (err != 0 || val == 0U || val > UINT16_MAX) {
		shell_error(shell, "invalid port: %s", argv[1]);
		return -EINVAL;
	}
	port = (uint16_t)val;

	if (argc >= 3U) {
		ret = parse_u32(shell, argv[2], 1U, 600000U, &duration_ms);
		if (ret != 0) {
			return ret;
		}
	}

	sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	ret = set_recv_timeout(sock, NETTEST_SPEED_REPORT_MS);
	if (ret != 0) {
		(void)close(sock);
		return ret;
	}

	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr.s_addr = htonl(INADDR_ANY);

	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		shell_error(shell, "bind failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	shell_print(shell, "udp sink start on port %u, duration=%u ms",
		    port, duration_ms);

	start = k_uptime_get();
	last_report = start;

	while ((now = k_uptime_get()) - start < (int64_t)duration_ms) {
		received = recvfrom(sock, speed_buf, sizeof(speed_buf), 0,
				    (struct sockaddr *)&from, &from_len);
		if (received < 0) {
			if (errno == EAGAIN || errno == ETIMEDOUT) {
				continue;
			}
			shell_error(shell, "recvfrom failed: %d", errno);
			(void)close(sock);
			return -errno;
		}

		bytes += (uint64_t)received;
		packets++;

		if (received >= (ssize_t)sizeof(uint32_t)) {
			uint32_t seq;

			memcpy(&seq, speed_buf, sizeof(seq));
			seq = ntohl(seq);
			if (packets > 1U && seq != expected_seq) {
				lost += (seq > expected_seq) ?
					(seq - expected_seq) : 1U;
			}
			expected_seq = seq + 1U;
		}

		if (now - last_report >= NETTEST_SPEED_REPORT_MS) {
			uint32_t kbps = calc_kbps(bytes - last_bytes,
						  now - last_report);

			shell_print(shell, "udp rx: %u.%03u Mbps",
				    kbps / 1000U, kbps % 1000U);
			last_report = now;
			last_bytes = bytes;
		}
	}

	print_speed_result(shell, "udp speed rx", bytes, packets,
			   k_uptime_get() - start);
	shell_print(shell, "udp speed rx: estimated lost packets=%u", lost);
	(void)close(sock);
	return 0;
}

static int cmd_tcp_speed(const struct shell *shell, size_t argc, char **argv)
{
	static uint8_t speed_buf[NETTEST_SPEED_PAYLOAD];
	struct sockaddr_in target = {0};
	struct in_addr addr;
	uint32_t duration_ms = NETTEST_SPEED_DURATION_MS;
	uint32_t len = NETTEST_SPEED_PAYLOAD;
	uint64_t bytes = 0U;
	uint32_t packets = 0U;
	int64_t start;
	int64_t now;
	int64_t last_report;
	uint64_t last_bytes = 0U;
	size_t offset;
	uint16_t port;
	ssize_t sent;
	int sock;
	int ret;

	if (argc < 3U || argc > 5U) {
		shell_error(shell,
			    "usage: nettest tcp speed <ip> <port> [len] [duration_ms]");
		return -EINVAL;
	}

	ret = parse_ipv4(shell, argv[1], &addr);
	if (ret != 0) {
		return ret;
	}

	{
		unsigned long p = shell_strtoul(argv[2], 0, &ret);

		if (ret != 0 || p == 0U || p > UINT16_MAX) {
			shell_error(shell, "invalid port: %s", argv[2]);
			return -EINVAL;
		}
		port = (uint16_t)p;
	}

	if (argc >= 4U) {
		ret = parse_u32(shell, argv[3], 1U, NETTEST_SPEED_PAYLOAD, &len);
		if (ret != 0) {
			return ret;
		}
	}

	if (argc >= 5U) {
		ret = parse_u32(shell, argv[4], 1U, 600000U, &duration_ms);
		if (ret != 0) {
			return ret;
		}
	}

	sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	target.sin_family = AF_INET;
	target.sin_port = htons(port);
	target.sin_addr = addr;

	if (connect(sock, (struct sockaddr *)&target, sizeof(target)) < 0) {
		shell_error(shell, "connect failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	fill_speed_payload(speed_buf, len, 0U);

	shell_print(shell, "tcp speed start -> %s:%u, len=%u, duration=%u ms",
		    argv[1], port, len, duration_ms);

	start = k_uptime_get();
	last_report = start;

	while ((now = k_uptime_get()) - start < (int64_t)duration_ms) {
		offset = 0U;
		while (offset < len) {
			sent = send(sock, speed_buf + offset, len - offset, 0);
			if (sent < 0) {
				shell_error(shell, "send failed: %d", errno);
				(void)close(sock);
				return -errno;
			}
			offset += (size_t)sent;
		}
		bytes += (uint64_t)len;
		packets++;

		if (now - last_report >= NETTEST_SPEED_REPORT_MS) {
			uint32_t kbps = calc_kbps(bytes - last_bytes,
						  now - last_report);

			shell_print(shell, "tcp tx: %u.%03u Mbps",
				    kbps / 1000U, kbps % 1000U);
			last_report = now;
			last_bytes = bytes;
		}
	}

	print_speed_result(shell, "tcp speed tx", bytes, packets,
			   k_uptime_get() - start);
	(void)close(sock);
	return 0;
}

static int cmd_tcp_sink(const struct shell *shell, size_t argc, char **argv)
{
	static uint8_t speed_buf[NETTEST_SPEED_PAYLOAD];
	struct sockaddr_in local = {0};
	struct sockaddr_in from = {0};
	socklen_t from_len = sizeof(from);
	uint32_t duration_ms = NETTEST_SPEED_DURATION_MS;
	uint64_t bytes = 0U;
	uint32_t packets = 0U;
	int64_t start;
	int64_t now;
	int64_t last_report;
	uint64_t last_bytes = 0U;
	uint16_t port;
	ssize_t received;
	int sock;
	int client;
	int ret;
	int err = 0;
	int opt = 1;

	if (argc < 2U || argc > 3U) {
		shell_error(shell, "usage: nettest tcp sink <port> [duration_ms]");
		return -EINVAL;
	}

	{
		unsigned long p = shell_strtoul(argv[1], 0, &err);

		if (err != 0 || p == 0U || p > UINT16_MAX) {
			shell_error(shell, "invalid port: %s", argv[1]);
			return -EINVAL;
		}
		port = (uint16_t)p;
	}

	if (argc >= 3U) {
		ret = parse_u32(shell, argv[2], 1U, 600000U, &duration_ms);
		if (ret != 0) {
			return ret;
		}
	}

	sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock < 0) {
		shell_error(shell, "socket failed: %d", errno);
		return -errno;
	}

	ret = setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
	if (ret < 0) {
		shell_error(shell, "setsockopt failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr.s_addr = htonl(INADDR_ANY);

	if (bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
		shell_error(shell, "bind failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	if (listen(sock, 1) < 0) {
		shell_error(shell, "listen failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	shell_print(shell, "tcp sink start on port %u, waiting for connection...",
		    port);

	client = accept(sock, (struct sockaddr *)&from, &from_len);
	if (client < 0) {
		shell_error(shell, "accept failed: %d", errno);
		(void)close(sock);
		return -errno;
	}

	ret = set_recv_timeout(client, NETTEST_SPEED_REPORT_MS);
	if (ret != 0) {
		(void)close(client);
		(void)close(sock);
		return ret;
	}

	shell_print(shell, "tcp sink connected, duration=%u ms", duration_ms);

	start = k_uptime_get();
	last_report = start;

	while ((now = k_uptime_get()) - start < (int64_t)duration_ms) {
		received = recv(client, speed_buf, sizeof(speed_buf), 0);
		if (received < 0) {
			if (errno == EAGAIN || errno == ETIMEDOUT) {
				continue;
			}
			shell_error(shell, "recv failed: %d", errno);
			(void)close(client);
			(void)close(sock);
			return -errno;
		}
		if (received == 0) {
			shell_print(shell, "tcp peer closed connection");
			break;
		}

		bytes += (uint64_t)received;
		packets++;

		if (now - last_report >= NETTEST_SPEED_REPORT_MS) {
			uint32_t kbps = calc_kbps(bytes - last_bytes,
						  now - last_report);

			shell_print(shell, "tcp rx: %u.%03u Mbps",
				    kbps / 1000U, kbps % 1000U);
			last_report = now;
			last_bytes = bytes;
		}
	}

	print_speed_result(shell, "tcp speed rx", bytes, packets,
			   k_uptime_get() - start);
	(void)close(client);
	(void)close(sock);
	return 0;
}

static int cmd_help(const struct shell *shell, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(shell,
		    "Usage:\n"
		    "  nettest status\n"
		    "  nettest udp send <ip> <port> <len>\n"
		    "  nettest udp recv <port> <timeout_ms> [len]\n"
		    "  nettest udp speed <ip> <port> [len] [duration_ms]\n"
		    "  nettest udp sink <port> [duration_ms]\n"
		    "  nettest tcp send <ip> <port> <len>\n"
		    "  nettest tcp recv <port> <timeout_ms>\n"
		    "  nettest tcp speed <ip> <port> [len] [duration_ms]\n"
		    "  nettest tcp sink <port> [duration_ms]\n"
		    "  nettest help\n"
		    "\n"
		    "send/recv len max: %u bytes\n"
		    "speed len max: %u bytes, default duration: %u ms\n"
		    "\n"
		    "Other shell commands:\n"
		    "  net ping <ip>          ICMP echo test (NET_SHELL)\n"
		    "  mdio scan/read/write   PHY register access (MDIO_SHELL)\n"
		    "  zperf udp|tcp ...      iperf2-compatible throughput test\n",
		    NETTEST_MAX_PAYLOAD, NETTEST_SPEED_PAYLOAD,
		    NETTEST_SPEED_DURATION_MS);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(udp_sub,
	SHELL_CMD_ARG(send, NULL,
		      "nettest udp send <ip> <port> <len>",
		      cmd_udp_send, 4, 0),
	SHELL_CMD_ARG(recv, NULL,
		      "nettest udp recv <port> <timeout_ms> [len]",
		      cmd_udp_recv, 3, 1),
	SHELL_CMD_ARG(speed, NULL,
		      "nettest udp speed <ip> <port> [len] [duration_ms]",
		      cmd_udp_speed, 3, 2),
	SHELL_CMD_ARG(sink, NULL,
		      "nettest udp sink <port> [duration_ms]",
		      cmd_udp_sink, 2, 1),
	SHELL_SUBCMD_SET_END
);

SHELL_STATIC_SUBCMD_SET_CREATE(tcp_sub,
	SHELL_CMD_ARG(send, NULL,
		      "nettest tcp send <ip> <port> <len>",
		      cmd_tcp_send, 4, 0),
	SHELL_CMD_ARG(recv, NULL,
		      "nettest tcp recv <port> <timeout_ms>",
		      cmd_tcp_recv, 3, 0),
	SHELL_CMD_ARG(speed, NULL,
		      "nettest tcp speed <ip> <port> [len] [duration_ms]",
		      cmd_tcp_speed, 3, 2),
	SHELL_CMD_ARG(sink, NULL,
		      "nettest tcp sink <port> [duration_ms]",
		      cmd_tcp_sink, 2, 1),
	SHELL_SUBCMD_SET_END
);

SHELL_STATIC_SUBCMD_SET_CREATE(nettest_sub,
	SHELL_CMD_ARG(status, NULL,
		      "Show default interface status",
		      cmd_status, 1, 0),
	SHELL_CMD(udp, &udp_sub, "UDP test commands", NULL),
	SHELL_CMD(tcp, &tcp_sub, "TCP test commands", NULL),
	SHELL_CMD_ARG(help, NULL,
		      "Show nettest usage",
		      cmd_help, 1, 0),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(nettest, &nettest_sub, "Network socket test commands", NULL);
