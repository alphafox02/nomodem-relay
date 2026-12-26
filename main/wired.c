/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The wired side of the relay: the Function CoreBoard's Ethernet port (on-chip EMAC, Motorcomm YT8531 over RGMII),
 * a fixed address and a DHCP server for whatever plugs in. The PHY setup follows ESP-IDF's ethernet/basic example. */
#include "wired.h"

#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "sdkconfig.h"

static const char *TAG = "wired";

/* The board's PHY reset line. */
#define PHY_RESET_GPIO 7

static volatile bool link_up;

/* The YT8531 turns auto-negotiation off on reset, and RGMII needs about 2 ns of clock delay each way. */
static esp_err_t yt8531_setup(esp_eth_handle_t eth)
{
	bool autoneg = true;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_S_AUTONEGO, &autoneg), TAG, "auto-negotiation");

	uint32_t value;
	esp_eth_phy_reg_rw_data_t reg = {.reg_value_p = &value};
	/* Extended register 0xA001 (chip config), bit 8: RX clock delay on. */
	value = 0xA001;
	reg.reg_addr = 0x1E;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_WRITE_PHY_REG, &reg), TAG, "select 0xA001");
	reg.reg_addr = 0x1F;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_READ_PHY_REG, &reg), TAG, "read 0xA001");
	value |= 1U << 8;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_WRITE_PHY_REG, &reg), TAG, "write 0xA001");
	/* Extended register 0xA003 (RGMII config 1), bits 7:0: TX delay, 13 steps of 150 ps for both speeds. */
	value = 0xA003;
	reg.reg_addr = 0x1E;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_WRITE_PHY_REG, &reg), TAG, "select 0xA003");
	reg.reg_addr = 0x1F;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_READ_PHY_REG, &reg), TAG, "read 0xA003");
	value = (value & ~0xFFU) | (13U << 4) | 13U;
	ESP_RETURN_ON_ERROR(esp_eth_ioctl(eth, ETH_CMD_WRITE_PHY_REG, &reg), TAG, "write 0xA003");
	return ESP_OK;
}

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
	(void)arg;
	(void)base;
	(void)data;
	if (id == ETHERNET_EVENT_CONNECTED) {
		link_up = true;
		ESP_LOGI(TAG, "cable in");
	} else if (id == ETHERNET_EVENT_DISCONNECTED) {
		link_up = false;
		ESP_LOGI(TAG, "cable out");
	}
}

bool wired_link_up(void)
{
	return link_up;
}

esp_netif_t *wired_start(void)
{
	esp_netif_ip_info_t ip = {0};
	ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
	if (esp_netif_str_to_ip4(CONFIG_LTE_RELAY_WIRED_ADDRESS, &ip.ip) != ESP_OK) {
		ESP_LOGE(TAG, "bad wired address \"%s\"", CONFIG_LTE_RELAY_WIRED_ADDRESS);
		return NULL;
	}

	eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
	eth_esp32_emac_config_t emac_config = ETH_ESP32_EMAC_DEFAULT_CONFIG(); /* the board's RGMII pins */
	eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
	phy_config.phy_addr = -1; /* found on the bus */
	phy_config.reset_gpio_num = PHY_RESET_GPIO;

	esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_config, &mac_config);
	esp_eth_phy_t *phy = mac ? esp_eth_phy_new_generic(&phy_config) : NULL;
	esp_eth_handle_t eth = NULL;
	const esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
	if (!phy || esp_eth_driver_install(&config, &eth) != ESP_OK) {
		ESP_LOGE(TAG, "no Ethernet driver");
		if (phy) phy->del(phy);
		if (mac) mac->del(mac);
		return NULL;
	}
	if (yt8531_setup(eth) != ESP_OK) ESP_LOGW(TAG, "PHY setup incomplete: the link may not come up");

	/* A fixed address and a DHCP server; never the default route (the uplink is LTE). */
	esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
#ifdef CONFIG_RELAY_STATIC_LINK
	base.flags = ESP_NETIF_FLAG_AUTOUP;
#else
	base.flags = (esp_netif_flags_t)(ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP);
#endif
	base.ip_info = &ip;
	base.route_prio = 1;
	const esp_netif_config_t netif_config = {.base = &base, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
	esp_netif_t *netif = esp_netif_new(&netif_config);
	esp_eth_netif_glue_handle_t glue = netif ? esp_eth_new_netif_glue(eth) : NULL;
	if (!glue || esp_netif_attach(netif, glue) != ESP_OK) {
		ESP_LOGE(TAG, "no wired interface");
		goto fail;
	}
	if (esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL) != ESP_OK) {
		ESP_LOGE(TAG, "no Ethernet events");
		goto fail;
	}
	if (esp_eth_start(eth) != ESP_OK) {
		ESP_LOGE(TAG, "Ethernet did not start");
		(void)esp_event_handler_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event);
		goto fail;
	}
	ESP_LOGI(TAG, "wired side at " IPSTR "/24", IP2STR(&ip.ip));
	return netif;

fail:
	if (glue) (void)esp_eth_del_netif_glue(glue);
	if (netif) esp_netif_destroy(netif);
	(void)esp_eth_driver_uninstall(eth);
	phy->del(phy);
	mac->del(mac);
	return NULL;
}
