#pragma once

#include <stddef.h>
#include "esp_err.h"
#include "mqtt_client.h"

typedef void (*mqtt_tls_connected_cb_t)(void *user_ctx);
typedef void (*mqtt_tls_disconnected_cb_t)(void *user_ctx);
typedef void (*mqtt_tls_message_cb_t)(const char *topic, const char *data, size_t data_len, void *user_ctx);

typedef struct {
    // e.g. "mqtts://host:port". Required.
    const char *broker_uri;

    // PEM-encoded CA certificate used to verify the broker, NUL-terminated.
    // Required for a mqtts:// broker_uri.
    const char *ca_cert_pem;

    // Optional username/password authentication.
    const char *username;
    const char *password;

    // Required, must be unique per device on the broker.
    const char *client_id;

    // Optional callbacks, called from the MQTT client's event loop context.
    mqtt_tls_connected_cb_t on_connected;
    mqtt_tls_disconnected_cb_t on_disconnected;
    mqtt_tls_message_cb_t on_message;
    void *user_ctx;
} mqtt_tls_client_config_t;

// Initializes and starts the MQTT client. Connection happens asynchronously;
// use on_connected/on_disconnected or mqtt_tls_client_is_connected() to track
// state.
esp_err_t mqtt_tls_client_start(const mqtt_tls_client_config_t *cfg);

// Publishes to a topic. Returns false if not currently connected or if the
// publish call failed.
bool mqtt_tls_client_publish(const char *topic, const char *payload, int len, int qos, bool retain);

// Subscribes to a topic; messages arrive via the on_message callback given to
// mqtt_tls_client_start(). Returns false if not currently connected or if the
// subscribe call failed. Re-subscribe from on_connected to survive reconnects.
bool mqtt_tls_client_subscribe(const char *topic, int qos);

bool mqtt_tls_client_is_connected(void);
