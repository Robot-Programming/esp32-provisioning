#include "mqtt_tls_client.h"

#include <string.h>
#include "esp_log.h"

static const char *TAG = "mqtt_tls_client";

static esp_mqtt_client_handle_t s_client;
static bool s_connected;

static mqtt_tls_connected_cb_t s_on_connected;
static mqtt_tls_disconnected_cb_t s_on_disconnected;
static mqtt_tls_message_cb_t s_on_message;
static void *s_user_ctx;

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                                int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    switch (event->event_id) {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(TAG, "connected");
            s_connected = true;
            if (s_on_connected) {
                s_on_connected(s_user_ctx);
            }
            break;
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "disconnected");
            s_connected = false;
            if (s_on_disconnected) {
                s_on_disconnected(s_user_ctx);
            }
            break;
        case MQTT_EVENT_DATA:
            if (s_on_message) {
                // event->topic/data are not NUL-terminated; copy into local
                // NUL-terminated buffers before handing them to the callback.
                char topic[128];
                size_t topic_len = event->topic_len < sizeof(topic) - 1 ? event->topic_len : sizeof(topic) - 1;
                memcpy(topic, event->topic, topic_len);
                topic[topic_len] = '\0';

                s_on_message(topic, event->data, event->data_len, s_user_ctx);
            }
            break;
        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "error");
            break;
        default:
            break;
    }
}

esp_err_t mqtt_tls_client_start(const mqtt_tls_client_config_t *cfg)
{
    s_on_connected = cfg->on_connected;
    s_on_disconnected = cfg->on_disconnected;
    s_on_message = cfg->on_message;
    s_user_ctx = cfg->user_ctx;

    const esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = cfg->broker_uri,
        .broker.verification.certificate = cfg->ca_cert_pem,
        .broker.verification.certificate_len = cfg->ca_cert_pem ? strlen(cfg->ca_cert_pem) + 1 : 0,
        .credentials.username = cfg->username,
        .credentials.authentication.password = cfg->password,
        .credentials.client_id = cfg->client_id,
    };

    s_client = esp_mqtt_client_init(&mqtt_cfg);
    if (!s_client) {
        return ESP_FAIL;
    }

    esp_err_t err = esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }

    return esp_mqtt_client_start(s_client);
}

bool mqtt_tls_client_publish(const char *topic, const char *payload, int len, int qos, bool retain)
{
    if (!s_connected || !s_client) {
        return false;
    }
    return esp_mqtt_client_publish(s_client, topic, payload, len, qos, retain) >= 0;
}

bool mqtt_tls_client_subscribe(const char *topic, int qos)
{
    if (!s_connected || !s_client) {
        return false;
    }
    return esp_mqtt_client_subscribe(s_client, topic, qos) >= 0;
}

bool mqtt_tls_client_is_connected(void)
{
    return s_connected;
}
