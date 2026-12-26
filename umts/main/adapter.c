// SPDX-License-Identifier: AGPL-3.0-or-later
/* One pending Ethernet sender. Only the radio task calls these functions. */
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "lab_udp.h"
#include "lab_wired.h"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "wired.h"
static int64_t now_us(void) { return esp_timer_get_time(); }
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static int64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
#endif

static int fd = -1;
static struct sockaddr_in local, peer;
static int pending, primed;
static uint8_t first[LAB_SENSOR_MAX];

int lab_wired_start(void)
{
	local.sin_family = AF_INET;
	local.sin_port = htons(CONFIG_LTE_RELAY_PORT);
	if (inet_pton(AF_INET, CONFIG_LTE_RELAY_WIRED_ADDRESS, &local.sin_addr) != 1)
		return -EINVAL;
#ifdef ESP_PLATFORM
	/* esp_sdr_init() created the default event loop before calling us. */
	if (esp_netif_init() != ESP_OK || !wired_start())
		return -ENETDOWN;
#endif
	return 0;
}

void lab_wired_close(void)
{
	if (fd >= 0) close(fd);
	fd = -1;
	primed = 0;
	memset(first, 0, sizeof first);
	pending = 0;
	memset(&peer, 0, sizeof peer);
}

int lab_wired_arm(void)
{
	if (fd >= 0) return -EBUSY;
#ifdef ESP_PLATFORM
#if CONFIG_UMTS_WIRED_AUTONOMOUS
	/* An unattended sensor might be cabled after the board has booted. */
	while (!wired_link_up()) vTaskDelay(pdMS_TO_TICKS(100));
#else
	/* Let the PHY finish auto-negotiating after the UART resets the board. */
	for (int i = 0; i < 50 && !wired_link_up(); i++)
		vTaskDelay(pdMS_TO_TICKS(50));
	if (!wired_link_up()) return -ENETDOWN;
#endif
#endif
	fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd < 0) return -errno;
	if (fd >= FD_SETSIZE || bind(fd, (struct sockaddr *)&local, sizeof local)) {
		int rc = fd >= FD_SETSIZE ? -EMFILE : -errno;
		lab_wired_close();
		return rc;
	}
	return 0;
}

int lab_wired_prime(void)
{
	if (primed) return -EBUSY;
	int n = lab_wired_read(first, sizeof first);
	if (n > 0) primed = n;
	return n;
}

int lab_wired_read(uint8_t *data, unsigned capacity)
{
	if (!data || capacity < LAB_SENSOR_MAX) return -EINVAL;
	if (fd < 0) return -ENOTCONN;
	if (primed) {
		int n = primed;
		memcpy(data, first, n);
		primed = 0;
		return n;
	}
	if (pending) return -EBUSY;
	const int64_t until = now_us() + 2000000;
	for (;;) {
		int64_t left = until - now_us();
		if (left <= 0) return 0;
		struct timeval timeout = {.tv_sec=left / 1000000, .tv_usec=left % 1000000};
		fd_set readers;
		FD_ZERO(&readers);
		FD_SET(fd, &readers);
		int rc = select(fd + 1, &readers, NULL, NULL, &timeout);
		if (rc < 0 && errno == EINTR) continue;
		if (rc <= 0) return rc ? -errno : 0;
		/* One extra byte detects truncation, even without MSG_TRUNC support. */
		uint8_t buf[LAB_SENSOR_MAX + 1];
		socklen_t size = sizeof peer;
		int n = recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&peer, &size);
		if (n < 0) return -errno;
		uint32_t ip = ntohl(peer.sin_addr.s_addr), host = ip & 255u;
		if (!n || n > LAB_SENSOR_MAX || size != sizeof peer || peer.sin_family != AF_INET ||
		    !peer.sin_port || !host || host == 255 || ((ip ^ ntohl(local.sin_addr.s_addr)) >> 8))
			continue;
		memcpy(data, buf, n);
		pending = 1;
		return n;
	}
}

int lab_wired_send(const uint8_t *data, unsigned length)
{
	if (!pending || primed || fd < 0) return -ENOTCONN;
	if (!data || !length || length > LAB_REPLY_MAX) return -EINVAL;
	pending = 0;
#ifdef ESP_PLATFORM
	if (!wired_link_up()) return -ENETDOWN;
#endif
	int n = sendto(fd, data, length, 0, (struct sockaddr *)&peer, sizeof peer);
	return n < 0 ? -errno : ((unsigned)n == length ? 0 : -EIO);
}
