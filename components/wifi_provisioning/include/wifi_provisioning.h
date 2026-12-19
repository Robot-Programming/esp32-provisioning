#pragma once

#include <stdbool.h>

typedef struct {
    // SSID of the open AP started when no working Wi-Fi credentials are
    // available. Required.
    const char *ap_ssid;

    // Max STA connection attempts before falling back to the AP + captive
    // portal. 0 uses a sensible default (5).
    int sta_connect_retries;

    // Timeout in ms waiting for an IP address before giving up on a single
    // connection attempt. 0 uses a sensible default (10000).
    int sta_connect_timeout_ms;
} wifi_provisioning_config_t;

// Tries to connect using Wi-Fi credentials stored in NVS (if any).
// If there are none, or the connection repeatedly fails, starts an open AP
// (named cfg->ap_ssid) with a captive portal so the user can enter new
// Wi-Fi credentials from a phone or laptop. Blocks until station mode is
// actually connected and has an IP address; reboots the device once new
// credentials are submitted through the portal.
//
// Requires nvs_flash_init() to have been called already (e.g. at the start
// of app_main()); aborts with a clear log message if NVS isn't initialized.
void wifi_provisioning_connect(const wifi_provisioning_config_t *cfg);

// Erases any Wi-Fi credentials stored in NVS, forcing the captive portal
// on the next call to wifi_provisioning_connect().
void wifi_provisioning_reset_credentials(void);
