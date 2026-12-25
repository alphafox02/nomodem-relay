/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* lte_relay: a wired sensor reaches a server over LTE. The sensor sends UDP datagrams to the board's wired address
 * (CONFIG_LTE_RELAY_PORT); the board forwards each one over LTE to CONFIG_LTE_RELAY_SERVER and sends the server's
 * replies back to the sensor. While the board signs in again, datagrams wait in a queue. Guide: README.md. */
#include <errno.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "lwip/sockets.h"

#include "lab_shell.h"
#include "lte_netif.h"
#include "sdr_os.h"
#include "wired.h"

void lab_console_start(void);

/* The link's MTU is 80 bytes: 52 bytes of UDP payload. */
#define RELAY_MAX     52
#define STATS_EVERY_MS 60000
/* After a refused send, wait before the next one: the link takes about one datagram a second. */
#define BACKOFF_MS    500
/* While idle, send an empty datagram to the server this often so the connected link keeps its address instead of
 * signing in again (the hold window tears down after a few idle seconds). Kept well under that window. */
#define KEEPALIVE_MS  5000
/* Acknowledged mode (CONFIG_LTE_RELAY_ACK): a 2-byte sequence number before each datagram, up to ACK_WINDOW
 * datagrams waiting for their answer, each sent again RESEND_MS after the last try and after every new sign-in. */
#define ACK_HEADER    2
#define ACK_WINDOW    4
#define RESEND_MS     4000
#ifdef CONFIG_LTE_RELAY_ACK
#define RELAY_ACK     1
#define SENSOR_MAX    (RELAY_MAX - ACK_HEADER)
#else
#define RELAY_ACK     0
#define SENSOR_MAX    RELAY_MAX
#endif

static const char *TAG = "lte_relay";

static EventGroupHandle_t events;
#define GOT_IP_BIT BIT0

static esp_netif_t *lte;
/* Counts the times LTE got an address (event task); the relay loop resends what is unanswered when it changes. */
static volatile uint32_t lte_ups;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	if (base == IP_EVENT && id == IP_EVENT_PPP_GOT_IP) {
		const ip_event_got_ip_t *event = data;
		esp_netif_set_default_netif(lte);
		lte_ups++;
		xEventGroupSetBits(events, GOT_IP_BIT);
		ESP_LOGI(TAG, "LTE up: " IPSTR, IP2STR(&event->ip_info.ip));
	} else if (base == IP_EVENT && id == IP_EVENT_PPP_LOST_IP) {
		xEventGroupClearBits(events, GOT_IP_BIT);
		ESP_LOGI(TAG, "LTE down: signing in again");
	} else if (base == LTE_EVENT && id == LTE_EVENT_DISCONNECTED) {
		const struct lte_event_disconnected *event = data;
		if (!event->had_ip) ESP_LOGI(TAG, "sign-in failed: %s", lte_ue_err_text(event->reason));
	}
}

static bool lte_up(void)
{
	return xEventGroupGetBits(events) & GOT_IP_BIT;
}

static uint32_t now_ms(void)
{
	return (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
}

/* Datagrams waiting for a link, oldest first. In PSRAM: internal RAM belongs to the radio. */
struct held {
	uint8_t size;
	bool acked;		/* acknowledged mode: answered, removed once it reaches the head */
	uint8_t sends;		/* acknowledged mode: tries so far */
	uint16_t seq;
	uint32_t sent_at;	/* acknowledged mode: last try, ms */
	uint8_t data[SENSOR_MAX];
};
static struct held *queue;
static unsigned head, count;
static uint16_t next_seq;

static bool queue_init(void)
{
	queue = heap_caps_calloc(CONFIG_LTE_RELAY_QUEUE, sizeof(*queue), MALLOC_CAP_SPIRAM);
	return queue != NULL;
}

/* false when the queue was full and the oldest datagram made room. */
static bool queue_push(const uint8_t *data, size_t size)
{
	const bool room = count < CONFIG_LTE_RELAY_QUEUE;
	if (!room) {
		head = (head + 1U) % CONFIG_LTE_RELAY_QUEUE;
		count--;
	}
	struct held *slot = &queue[(head + count) % CONFIG_LTE_RELAY_QUEUE];
	*slot = (struct held){.size = (uint8_t)size, .seq = next_seq++};
	memcpy(slot->data, data, size);
	count++;
	return room;
}

static void queue_pop(void)
{
	head = (head + 1U) % CONFIG_LTE_RELAY_QUEUE;
	count--;
}

static struct held *queue_at(unsigned i)
{
	return &queue[(head + i) % CONFIG_LTE_RELAY_QUEUE];
}

static struct {
	unsigned in, out, too_big, pushed_out, replies, refused, acked, resent;
} stats;

/* Acknowledged mode: an answer starting with seq. Returns true when it answers a datagram for the first time. */
static bool ack(uint16_t seq)
{
	const unsigned window = MIN(count, ACK_WINDOW);
	bool fresh = false;
	for (unsigned i = 0; i < window; i++) {
		struct held *h = queue_at(i);
		if (h->seq == seq && h->sends > 0 && !h->acked) {
			h->acked = true;
			stats.acked++;
			fresh = true;
			break;
		}
	}
	while (count > 0 && queue_at(0)->acked) queue_pop();
	return fresh;
}

/* Acknowledged mode: the first datagram in the window that is due, or NULL. */
static struct held *ack_due(uint32_t now)
{
	const unsigned window = MIN(count, ACK_WINDOW);
	for (unsigned i = 0; i < window; i++) {
		struct held *h = queue_at(i);
		if (!h->acked && (h->sends == 0 || now - h->sent_at >= RESEND_MS)) return h;
	}
	return NULL;
}

/* Acknowledged mode: after a new sign-in, every unanswered datagram in the window is due again (the old link's
 * answers went to the old address). */
static void ack_relink(uint32_t now)
{
	const unsigned window = MIN(count, ACK_WINDOW);
	for (unsigned i = 0; i < window; i++) {
		struct held *h = queue_at(i);
		if (h->sends > 0 && !h->acked) h->sent_at = now - RESEND_MS;
	}
}

/* Send the next datagram that is due. false when the stack refused it. */
static bool forward(int uplink, const struct sockaddr_in *server)
{
	if (!RELAY_ACK) {
		const struct held *next = queue_at(0);
		if (sendto(uplink, next->data, next->size, 0, (const struct sockaddr *)server, sizeof(*server)) !=
		    next->size) return false;
		stats.out++;
		queue_pop();
		return true;
	}
	const uint32_t now = now_ms();
	struct held *next = ack_due(now);
	if (next == NULL) return true;
	uint8_t packet[RELAY_MAX];
	packet[0] = (uint8_t)(next->seq >> 8);
	packet[1] = (uint8_t)next->seq;
	memcpy(packet + ACK_HEADER, next->data, next->size);
	const int size = ACK_HEADER + next->size;
	if (sendto(uplink, packet, (size_t)size, 0, (const struct sockaddr *)server, sizeof(*server)) != size) {
		return false;
	}
	if (next->sends++ == 0) stats.out++;
	else stats.resent++;
	if (next->sends == UINT8_MAX) next->sends = 1;	/* stays "sent"; never wraps to 0 */
	next->sent_at = now;
	return true;
}

static int udp_socket(uint32_t address, uint16_t port)
{
	const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s < 0) return -1;
	const struct sockaddr_in at = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = address};
	if (bind(s, (const struct sockaddr *)&at, sizeof(at)) != 0) {
		close(s);
		return -1;
	}
	return s;
}

static void relay(void)
{
	esp_ip4_addr_t wired_ip, server_ip;
	if (esp_netif_str_to_ip4(CONFIG_LTE_RELAY_SERVER, &server_ip) != ESP_OK) {
		ESP_LOGE(TAG, "bad server address \"%s\"", CONFIG_LTE_RELAY_SERVER);
		return;
	}
	if (esp_netif_str_to_ip4(CONFIG_LTE_RELAY_WIRED_ADDRESS, &wired_ip) != ESP_OK) {
		ESP_LOGE(TAG, "bad wired address \"%s\"", CONFIG_LTE_RELAY_WIRED_ADDRESS);
		return;
	}
	const struct sockaddr_in server = {.sin_family = AF_INET, .sin_port = htons(CONFIG_LTE_RELAY_SERVER_PORT),
					   .sin_addr.s_addr = server_ip.addr};
	const int wired = udp_socket(wired_ip.addr, CONFIG_LTE_RELAY_PORT);
	const int uplink = udp_socket(htonl(INADDR_ANY), 0);
	if (wired < 0 || uplink < 0) {
		ESP_LOGE(TAG, "no sockets");
		if (wired >= 0) close(wired);
		if (uplink >= 0) close(uplink);
		return;
	}
	ESP_LOGI(TAG, "sensors send to %s:%d; forwarding to %s:%d", CONFIG_LTE_RELAY_WIRED_ADDRESS,
		 CONFIG_LTE_RELAY_PORT, CONFIG_LTE_RELAY_SERVER, CONFIG_LTE_RELAY_SERVER_PORT);

	struct sockaddr_in sensor = {0};
	uint8_t buf[256];
	uint32_t hold_until = 0, last_stats = now_ms(), ups_seen = lte_ups, last_uplink = now_ms();
	for (;;) {
		fd_set ready;
		FD_ZERO(&ready);
		FD_SET(wired, &ready);
		FD_SET(uplink, &ready);
		struct timeval wait = {.tv_usec = 100000};
		if (select(MAX(wired, uplink) + 1, &ready, NULL, NULL, &wait) > 0) {
			if (FD_ISSET(wired, &ready)) {
				socklen_t len = sizeof(sensor);
				const int n = recvfrom(wired, buf, sizeof(buf), 0, (struct sockaddr *)&sensor, &len);
				if (n > SENSOR_MAX) {
					if (!stats.too_big++) ESP_LOGW(TAG, "datagrams over %d bytes are dropped", SENSOR_MAX);
				} else if (n > 0) {
					stats.in++;
					if (!queue_push(buf, (size_t)n)) stats.pushed_out++;
				}
			}
			if (FD_ISSET(uplink, &ready)) {
				struct sockaddr_in from;
				socklen_t len = sizeof(from);
				const int n = recvfrom(uplink, buf, sizeof(buf), 0, (struct sockaddr *)&from, &len);
				int skip = 0;
				if (n > 0 && from.sin_addr.s_addr == server.sin_addr.s_addr && RELAY_ACK) {
					/* Only an answer's first copy goes on to the sensor. */
					skip = n >= ACK_HEADER && ack((uint16_t)(buf[0] << 8 | buf[1])) ? ACK_HEADER : n;
				}
				if (n > skip && from.sin_addr.s_addr == server.sin_addr.s_addr && sensor.sin_port != 0 &&
				    sendto(wired, buf + skip, (size_t)(n - skip), 0, (const struct sockaddr *)&sensor,
					   sizeof(sensor)) == n - skip) {
					stats.replies++;
				}
			}
		}
		if (RELAY_ACK && ups_seen != lte_ups) {
			ups_seen = lte_ups;
			ack_relink(now_ms());
		}
		/* Forward while the link is up: the oldest datagram, or in acknowledged mode the next one due. */
		if (count > 0 && lte_up() && (int32_t)(now_ms() - hold_until) >= 0) {
			if (forward(uplink, &server)) last_uplink = now_ms();
			else {
				stats.refused++;
				hold_until = now_ms() + BACKOFF_MS;
			}
		}
		/* Idle: a periodic empty datagram keeps the connected link (and its address) alive, so sensor traffic
		 * that resumes after a quiet spell is not met with a fresh sign-in. The server ignores it. */
		else if (lte_up() && (int32_t)(now_ms() - (last_uplink + KEEPALIVE_MS)) >= 0) {
			(void)sendto(uplink, buf, 0, 0, (const struct sockaddr *)&server, sizeof(server));
			last_uplink = now_ms();
		}
		if (now_ms() - last_stats >= STATS_EVERY_MS) {
			last_stats = now_ms();
			ESP_LOGI(TAG, "from sensors %u, forwarded %u, waiting %u, dropped (queue full %u, too big %u), "
				 "replies %u; cable %s, LTE %s; internal heap lowest %u", stats.in, stats.out, count,
				 stats.pushed_out, stats.too_big, stats.replies, wired_link_up() ? "in" : "out",
				 lte_up() ? "up" : "down", (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
			if (RELAY_ACK) ESP_LOGI(TAG, "acknowledged %u, sent again %u", stats.acked, stats.resent);
		}
	}
}

void app_main(void)
{
	events = xEventGroupCreate();
	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	if (!queue_init()) {
		ESP_LOGE(TAG, "no PSRAM for the queue");
		return;
	}
	if (!wired_start()) return;

	const struct lte_netif_config config = LTE_NETIF_CONFIG_DEFAULT();
	lte = lte_netif_create(&config);
	if (lte == NULL) {
		ESP_LOGE(TAG, "no memory for the LTE interface");
		return;
	}
	ESP_ERROR_CHECK(esp_event_handler_instance_register(LTE_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL));
	ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_PPP_GOT_IP, on_event, NULL, NULL));
	ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_PPP_LOST_IP, on_event, NULL, NULL));

	/* The SIM: the lab sends it over USB after every reset; a product calls lte_netif_set_sim(&sim) here. */
	lab_console_start();
	if (!lte_netif_has_sim()) ESP_LOGI(TAG, "waiting for the SIM (nomodem/scripts/load_sim.py)");
	while (!lte_netif_has_sim()) vTaskDelay(pdMS_TO_TICKS(200));

	const esp_err_t err = lte_netif_start(lte);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "lte_netif_start failed: %s", esp_err_to_name(err));
		return;
	}
	ESP_LOGI(TAG, "internal heap: free %u, lowest %u bytes", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
		 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
	relay();
}

/* ---- The lab's USB console (not LTE API): version, reset, softsim load <n> | status | clear (apps/lab_shell.c).
 * A product loads its SIM with lte_netif_set_sim and needs none of this. ---- */

static int sim_install(const char *hex, size_t len)
{
	return lte_netif_set_sim_profile(hex, len) == ESP_OK ? 0 : -1;
}

static const char *sim_clear(void)
{
	return lte_netif_set_sim(NULL) == ESP_OK ? "SoftSIM profile empty" : "SoftSIM busy: the LTE library runs";
}

static bool no_more(char **w, int n)
{
	(void)w;
	(void)n;
	return false;
}

static const struct lab_shell shell = {
	.stamp = LTE_BUILD_STAMP,
	.sim_install = sim_install, .sim_loaded = lte_netif_has_sim, .sim_clear = sim_clear, .run = no_more,
};

static void console_task(void *arg)
{
	(void)arg;
	lab_shell_run(&shell);
}

void lab_console_start(void)
{
	sdr_os_init();
	esp_log_set_vprintf(sdr_console_vprintf);
	if (xTaskCreatePinnedToCore(console_task, "console", 4096, NULL, 2, NULL, 0) != pdPASS) {
		sdr_console_printf("lte_relay: no memory for the console task\n");
	}
}
