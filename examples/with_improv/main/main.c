/**
 * @file main.c
 * @brief ESP WiFi Config - Improv WiFi Example
 *
 * This example demonstrates WiFi provisioning using the Improv WiFi standard
 * (https://www.improv-wifi.com/) alongside the existing custom BLE GATT interface.
 *
 * Provisioning methods available:
 *   - Improv BLE: Use Chrome/Edge Web Bluetooth (improv-wifi.com) or ESPHome app
 *   - Improv Serial: Use Chrome/Edge Web Serial (improv-wifi.com)
 *   - Custom BLE GATT (0xFFE0): JSON-based protocol via Python CLI or custom app
 *   - Captive Portal: Connect to the SoftAP and configure via browser
 *
 * The Improv BLE service (UUID 00467768-...) coexists with the custom BLE
 * service (UUID 0xFFE0) — both are advertised simultaneously.
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_wifi_config.h"

static const char *TAG = "wifi_improv_example";

// LED GPIO for identify callback (adjust for your board)
// Set to -1 to disable
#define IDENTIFY_LED_GPIO  -1

#if IDENTIFY_LED_GPIO >= 0
#include "driver/gpio.h"
#endif

/**
 * Improv "Identify" callback — called when a client sends the Identify RPC.
 * Flash an LED or produce some visible/audible indication so the user
 * can confirm they're connecting to the right device.
 */
static void on_improv_identify(void)
{
    ESP_LOGI(TAG, "** IDENTIFY requested — flash LED or beep **");

#if IDENTIFY_LED_GPIO >= 0
    gpio_set_direction(IDENTIFY_LED_GPIO, GPIO_MODE_OUTPUT);
    for (int i = 0; i < 6; i++) {
        gpio_set_level(IDENTIFY_LED_GPIO, i % 2);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    gpio_set_level(IDENTIFY_LED_GPIO, 0);
#endif
}

static void on_wifi_connected(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    const wifi_connected_t *info = (const wifi_connected_t *)data;
    ESP_LOGI(TAG, "WiFi connected to %s (RSSI: %d dBm)", info->ssid, info->rssi);
}

static void on_wifi_disconnected(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    const wifi_disconnected_t *info = (const wifi_disconnected_t *)data;
    ESP_LOGW(TAG, "WiFi disconnected from %s (reason: %d)", info->ssid, info->reason);
}

static void on_wifi_got_ip(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    wifi_status_t status;
    if (wifi_cfg_get_status(&status) == ESP_OK) {
        ESP_LOGI(TAG, "Got IP: %s", status.ip);
    }
}

void app_main(void)
{
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_LOGI(TAG, "Starting WiFi Config with Improv WiFi example");

    // The default event loop must exist before registering handlers.
    // wifi_cfg_init() creates it too, but registering first is what catches
    // the events emitted during startup.
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // Subscribe to WiFi events
    esp_event_handler_register(WIFI_CFG_EVENT, WIFI_CFG_EVENT_CONNECTED,
                               on_wifi_connected, NULL);
    esp_event_handler_register(WIFI_CFG_EVENT, WIFI_CFG_EVENT_DISCONNECTED,
                               on_wifi_disconnected, NULL);
    esp_event_handler_register(WIFI_CFG_EVENT, WIFI_CFG_EVENT_GOT_IP,
                               on_wifi_got_ip, NULL);

    // Initialize WiFi Config with Improv + BLE + AP
    wifi_cfg_config_t config = {
        WIFI_CFG_DEFAULTS,   // required: init no longer patches unset fields

        // provisioning_mode defaults to WIFI_PROV_ON_FAILURE: AP+BLE+Improv
        // start when no networks are saved or every saved network fails.
        .stop_provisioning_on_connect = true,
        .provisioning_teardown_delay_ms = 5000,
        .enable_ap = true,

        // Improv BLE owns the BLE host in this example. To use the official
        // ESP-IDF Network Provisioning over BLE instead, disable
        // CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE and enable
        // CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING (mutually exclusive).
        // See the `with_ble` example for that flow.

    };

    // Nested sub-structs are set after the initialiser: a designated
    // initialiser for a nested struct replaces the whole sub-struct, blanking
    // what WIFI_CFG_DEFAULTS put there, and GCC warns (-Woverride-init).
    snprintf(config.default_ap.ssid, sizeof(config.default_ap.ssid),
             "ESP_{id}");
    // Improv WiFi — open standard for browser/app provisioning. Transports
    // are selected at compile time via Kconfig:
    //   CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y    (Web Bluetooth)
    //   CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y (Web Serial)
    config.improv.firmware_name    = "wifi_improv_example";
    config.improv.firmware_version = "1.0.0";
    config.improv.device_name      = "ESP32 Improv Demo";
    config.improv.on_identify      = on_improv_identify;  // LED on Identify RPC
    // The library's HTTP server stays up after provisioning (WIFI_HTTP_FULL),
    // so hand Improv clients a link to it. Leave unset to send no URL.
    config.improv.redirect_url     = "http://{ip}";

    ret = wifi_cfg_init(&config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize WiFi Config: %s", esp_err_to_name(ret));
        return;
    }

    ESP_LOGI(TAG, "WiFi Config initialized with Improv WiFi");
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "Provisioning options:");
    ESP_LOGI(TAG, "  1. Improv BLE: Open https://www.improv-wifi.com/ in Chrome/Edge");
    ESP_LOGI(TAG, "     Click 'Connect device via Bluetooth' and select this device");
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "  2. ESPHome Companion App (Android/iOS):");
    ESP_LOGI(TAG, "     The device will appear automatically for Improv provisioning");
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "  3. Custom BLE: Use Python CLI or custom app (UUID 0xFFE0)");
    ESP_LOGI(TAG, "     python wifi_ble_cli.py scan");
    ESP_LOGI(TAG, "     python wifi_ble_cli.py add \"SSID\" \"password\"");
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "  4. Captive Portal: Connect to AP 'ESP_xxxx'");
    ESP_LOGI(TAG, "     Then visit http://192.168.4.1");
    ESP_LOGI(TAG, "");

    // Wait for connection
    ESP_LOGI(TAG, "Waiting for WiFi connection...");
    ret = wifi_cfg_wait_connected(30000);

    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "WiFi connected successfully!");
    } else {
        ESP_LOGW(TAG, "WiFi connection timeout - use Improv, BLE, or captive portal");
    }

    // Main loop
    while (1) {
        if (wifi_cfg_is_connected()) {
            wifi_status_t status;
            if (wifi_cfg_get_status(&status) == ESP_OK) {
                ESP_LOGI(TAG, "Connected: %s - Signal: %d%%", status.ssid, status.quality);
            }
        } else {
            ESP_LOGW(TAG, "WiFi not connected - provision via Improv or other methods");
        }

        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
