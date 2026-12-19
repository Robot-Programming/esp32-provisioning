#include "wifi_provisioning.h"

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_prov";

#define NVS_NAMESPACE        "wifi_cfg"
#define NVS_KEY_SSID         "ssid"
#define NVS_KEY_PASSWORD     "password"

#define DEFAULT_STA_CONNECT_RETRIES     5
#define DEFAULT_STA_CONNECT_TIMEOUT_MS  10000

static EventGroupHandle_t s_event_group;
#define STA_GOT_IP_BIT   BIT0
#define STA_FAILED_BIT   BIT1

static httpd_handle_t s_http_server;
static int s_sta_retry_count;
static int s_sta_connect_retries;

static bool nvs_load_credentials(char *ssid, size_t ssid_len, char *password, size_t password_len)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }

    esp_err_t err = nvs_get_str(handle, NVS_KEY_SSID, ssid, &ssid_len);
    if (err != ESP_OK) {
        nvs_close(handle);
        return false;
    }

    size_t pw_len = password_len;
    err = nvs_get_str(handle, NVS_KEY_PASSWORD, password, &pw_len);
    nvs_close(handle);

    if (err != ESP_OK) {
        password[0] = '\0';
    }

    return strlen(ssid) > 0;
}

static esp_err_t nvs_save_credentials(const char *ssid, const char *password)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_str(handle, NVS_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(handle, NVS_KEY_PASSWORD, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }

    nvs_close(handle);
    return err;
}

void wifi_provisioning_reset_credentials(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    nvs_erase_all(handle);
    nvs_commit(handle);
    nvs_close(handle);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_retry_count++;
        if (s_sta_retry_count <= s_sta_connect_retries) {
            ESP_LOGW(TAG, "Wi-Fi disconnected, retry %d/%d", s_sta_retry_count, s_sta_connect_retries);
            esp_wifi_connect();
        } else {
            ESP_LOGW(TAG, "Wi-Fi connection failed after %d retries", s_sta_connect_retries);
            xEventGroupSetBits(s_event_group, STA_FAILED_BIT);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Wi-Fi connected, got IP");
        xEventGroupSetBits(s_event_group, STA_GOT_IP_BIT);
    }
}

// Tries to connect in STA mode with the given credentials.
// Returns true if an IP address was obtained before the timeout.
static bool try_connect_sta(const char *ssid, const char *password, int timeout_ms)
{
    s_event_group = xEventGroupCreate();
    s_sta_retry_count = 0;

    esp_netif_create_default_wifi_sta();

    esp_event_handler_instance_t wifi_handler, ip_handler;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, &wifi_handler);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, &ip_handler);

    wifi_config_t wifi_config = { 0 };
    strncpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_connect();

    ESP_LOGI(TAG, "Connecting to Wi-Fi SSID '%s'...", ssid);

    EventBits_t bits = xEventGroupWaitBits(s_event_group, STA_GOT_IP_BIT | STA_FAILED_BIT,
                                            pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));

    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler);
    esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_handler);
    vEventGroupDelete(s_event_group);
    s_event_group = NULL;

    if (bits & STA_GOT_IP_BIT) {
        return true;
    }

    esp_wifi_stop();
    return false;
}

// ---- Captive portal HTTP server ----

static char s_portal_html[512];

static void build_portal_html(const char *ap_ssid)
{
    snprintf(s_portal_html, sizeof(s_portal_html),
        "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<title>%s</title></head><body style='font-family:sans-serif;max-width:400px;margin:40px auto'>"
        "<h2>Configurazione Wi-Fi</h2>"
        "<form method='POST' action='/save'>"
        "<label>SSID<br><input name='ssid' maxlength='32' required></label><br><br>"
        "<label>Password<br><input name='password' type='password' maxlength='64'></label><br><br>"
        "<button type='submit'>Salva e riavvia</button>"
        "</form></body></html>",
        ap_ssid);
}

static esp_err_t url_decode(const char *src, char *dst, size_t dst_len)
{
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j < dst_len - 1; i++) {
        if (src[i] == '+') {
            dst[j++] = ' ';
        } else if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            char hex[3] = { src[i + 1], src[i + 2], '\0' };
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
    return ESP_OK;
}

static bool extract_form_field(const char *body, const char *key, char *out, size_t out_len)
{
    char needle[32];
    snprintf(needle, sizeof(needle), "%s=", key);

    const char *start = strstr(body, needle);
    if (!start) {
        return false;
    }
    start += strlen(needle);

    const char *end = strchr(start, '&');
    size_t raw_len = end ? (size_t)(end - start) : strlen(start);

    char raw[128];
    if (raw_len >= sizeof(raw)) {
        raw_len = sizeof(raw) - 1;
    }
    memcpy(raw, start, raw_len);
    raw[raw_len] = '\0';

    url_decode(raw, out, out_len);
    return true;
}

static esp_err_t root_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, s_portal_html, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t save_post_handler(httpd_req_t *req)
{
    char body[256] = { 0 };
    int len = httpd_req_recv(req, body, sizeof(body) - 1);
    if (len <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    body[len] = '\0';

    char ssid[33] = { 0 };
    char password[65] = { 0 };
    extract_form_field(body, "ssid", ssid, sizeof(ssid));
    extract_form_field(body, "password", password, sizeof(password));

    if (strlen(ssid) == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "SSID required");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Saving new Wi-Fi credentials for SSID '%s'", ssid);
    nvs_save_credentials(ssid, password);

    const char *resp = "<html><body><h3>Salvato. Il dispositivo si riavvia...</h3></body></html>";
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

// Catch-all handler: redirects any unknown path to the portal root,
// which is what makes phones/laptops pop up the captive portal screen.
static esp_err_t captive_redirect_handler(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static void start_portal_webserver(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 8;
    ESP_ERROR_CHECK(httpd_start(&s_http_server, &config));

    httpd_uri_t root_uri = { .uri = "/", .method = HTTP_GET, .handler = root_get_handler };
    httpd_register_uri_handler(s_http_server, &root_uri);

    httpd_uri_t save_uri = { .uri = "/save", .method = HTTP_POST, .handler = save_post_handler };
    httpd_register_uri_handler(s_http_server, &save_uri);

    // Common captive-portal probe paths used by OS network checks.
    static const char *probe_paths[] = {
        "/generate_204", "/gen_204", "/hotspot-detect.html",
        "/library/test/success.html", "/ncsi.txt", "/connecttest.txt",
    };
    for (size_t i = 0; i < sizeof(probe_paths) / sizeof(probe_paths[0]); i++) {
        httpd_uri_t uri = { .uri = probe_paths[i], .method = HTTP_GET, .handler = captive_redirect_handler };
        httpd_register_uri_handler(s_http_server, &uri);
    }
}

// Minimal DNS server that answers every query with the AP's own IP,
// so any domain the client's OS probes resolves back to this device.
static void dns_hijack_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "Failed to create DNS socket");
        vTaskDelete(NULL);
        return;
    }

    struct sockaddr_in server_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "Failed to bind DNS socket");
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    uint8_t buf[512];
    while (1) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int len = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&client_addr, &addr_len);
        if (len < 12) {
            continue;
        }

        // Turn the query into a minimal response pointing at 192.168.4.1.
        buf[2] = 0x81; // response, standard query
        buf[3] = 0x80; // recursion available
        buf[7] = 1;    // answer count = 1 (ancount low byte; qdcount already 1)

        uint8_t answer[16] = {
            0xc0, 0x0c,             // name: pointer to question
            0x00, 0x01,             // type A
            0x00, 0x01,             // class IN
            0x00, 0x00, 0x00, 0x3c, // TTL 60s
            0x00, 0x04,             // data length
            192, 168, 4, 1,         // AP IP address
        };

        if (len + (int)sizeof(answer) > (int)sizeof(buf)) {
            continue;
        }
        memcpy(buf + len, answer, sizeof(answer));
        sendto(sock, buf, len + sizeof(answer), 0, (struct sockaddr *)&client_addr, addr_len);
    }
}

static void start_provisioning_ap(const char *ap_ssid)
{
    ESP_LOGI(TAG, "Starting provisioning AP '%s'", ap_ssid);

    esp_netif_create_default_wifi_ap();

    wifi_config_t ap_config = {
        .ap = {
            .ssid_len = strlen(ap_ssid),
            .authmode = WIFI_AUTH_OPEN,
            .max_connection = 4,
        },
    };
    strncpy((char *)ap_config.ap.ssid, ap_ssid, sizeof(ap_config.ap.ssid) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    build_portal_html(ap_ssid);
    start_portal_webserver();
    xTaskCreate(dns_hijack_task, "dns_hijack", 3072, NULL, 5, NULL);

    ESP_LOGI(TAG, "Connect to Wi-Fi '%s' and open any website to configure", ap_ssid);
}

void wifi_provisioning_connect(const wifi_provisioning_config_t *cfg)
{
    nvs_stats_t nvs_stats;
    if (nvs_get_stats(NULL, &nvs_stats) == ESP_ERR_NVS_NOT_INITIALIZED) {
        ESP_LOGE(TAG, "NVS is not initialized. Call nvs_flash_init() in app_main() before wifi_provisioning_connect().");
        abort();
    }

    s_sta_connect_retries = cfg->sta_connect_retries > 0 ? cfg->sta_connect_retries : DEFAULT_STA_CONNECT_RETRIES;
    int timeout_ms = cfg->sta_connect_timeout_ms > 0 ? cfg->sta_connect_timeout_ms : DEFAULT_STA_CONNECT_TIMEOUT_MS;

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    wifi_init_config_t wifi_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_cfg));

    char ssid[33] = { 0 };
    char password[65] = { 0 };
    bool have_credentials = nvs_load_credentials(ssid, sizeof(ssid), password, sizeof(password));

    if (have_credentials) {
        if (try_connect_sta(ssid, password, timeout_ms)) {
            return;
        }
        ESP_LOGW(TAG, "Stored Wi-Fi credentials did not work");
    } else {
        ESP_LOGI(TAG, "No stored Wi-Fi credentials");
    }

    start_provisioning_ap(cfg->ap_ssid);

    // Stay here forever; save_post_handler() reboots the device once
    // new credentials are submitted.
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
