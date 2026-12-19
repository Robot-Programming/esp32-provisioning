# esp32-provisioning

Componenti ESP-IDF riutilizzabili tra progetti ESP32.

## Componenti

- **wifi_provisioning**: connessione Wi-Fi STA con credenziali salvate in NVS;
  se assenti o non funzionanti, avvia un AP + captive portal per inserirle da
  telefono/PC.
- **mqtt_tls_client**: wrapper sopra `esp-mqtt` per connettersi via MQTT su
  TLS con verifica tramite certificato CA, con callback per connessione,
  disconnessione e messaggi ricevuti.

## Uso in un progetto

Nel `main/idf_component.yml` del progetto:

```yaml
dependencies:
  wifi_provisioning:
    git: https://github.com/Robot-Programming/esp32-provisioning.git
    path: components/wifi_provisioning
  mqtt_tls_client:
    git: https://github.com/Robot-Programming/esp32-provisioning.git
    path: components/mqtt_tls_client
```

Per fissare una versione, aggiungi `version` o un tag/commit specifico una
volta che il repo ha dei tag di release (es. `version: "v1.0.0"`).

### wifi_provisioning

Requires NVS to already be initialized (via `nvs_flash_init()`) before calling
`wifi_provisioning_connect()` — it stores/reads Wi-Fi credentials in NVS but
does not initialize it itself. Call it once near the start of `app_main()`:

```c
#include "nvs_flash.h"
#include "wifi_provisioning.h"

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    wifi_provisioning_config_t cfg = {
        .ap_ssid = "MyDevice-Setup",
    };
    wifi_provisioning_connect(&cfg); // blocks until connected
}
```

### mqtt_tls_client

```c
#include "mqtt_tls_client.h"

extern const uint8_t ca_crt_start[] asm("_binary_ca_crt_start");

mqtt_tls_client_config_t cfg = {
    .broker_uri = "mqtts://host:port",
    .ca_cert_pem = (const char *)ca_crt_start,
    .username = "user",
    .password = "pass",
    .client_id = "my-device",
};
mqtt_tls_client_start(&cfg);

mqtt_tls_client_publish("topic", payload, len, /*qos=*/1, /*retain=*/false);
```
