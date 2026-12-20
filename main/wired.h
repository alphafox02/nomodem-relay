/* SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

#include <stdbool.h>

#include "esp_netif.h"

/* Starts the Ethernet port with CONFIG_LTE_RELAY_WIRED_ADDRESS/24 and a DHCP server. NULL on failure. */
esp_netif_t *wired_start(void);

/* true while a cable is in and the link is up. */
bool wired_link_up(void);
