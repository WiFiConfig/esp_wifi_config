/**
 * @file esp_wifi_config_priv.h
 * @brief Private header for WiFi Config internal use
 */

#pragma once

#include "esp_wifi_config.h"
#include "esp_wifi_config_platform.h"
#include "esp_wifi_config_log.h"
#include "esp_idf_version.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif


// =============================================================================
// Configuration Defaults - Typically set via menuconfig
// =============================================================================

/* SoftAP portal: WIFI_CFG_SOFTAP is 1 when it is compiled in.
 *
 * This has to be normalised rather than tested directly, because it is the
 * library's only feature switch that defaults to *on*, and that inverts what an
 * absent symbol means. Kconfig emits nothing at all for a bool set to n, so
 * `#ifdef CONFIG_WIFI_CFG_ENABLE_SOFTAP` -- the idiom every other switch here
 * uses -- cannot tell "the user turned it off" from "Kconfig never ran". For a
 * default-n option those are the same answer. For this one they are opposite,
 * and guessing wrong in a build path that does not process Kconfig.projbuild
 * would silently drop the provisioning portal from an image that has always had
 * it. Absent therefore has to mean on.
 *
 * CONFIG_WIFI_CFG_MAX_NETWORKS is the witness for "Kconfig ran": it is an int
 * with a default, so it is always emitted when the menu was processed and never
 * otherwise. This block must stay ahead of the #ifndef fallback below, which
 * defines that symbol itself and would destroy the evidence.
 */
#ifndef WIFI_CFG_SOFTAP
#if defined(CONFIG_WIFI_CFG_ENABLE_SOFTAP)
#define WIFI_CFG_SOFTAP 1
#elif !defined(CONFIG_WIFI_CFG_MAX_NETWORKS)
#define WIFI_CFG_SOFTAP 1   /* no Kconfig at all -- pre-option behaviour */
#else
#define WIFI_CFG_SOFTAP 0   /* Kconfig ran and the user said n */
#endif

#endif // WIFI_CFG_SOFTAP

#ifndef CONFIG_WIFI_CFG_MAX_NETWORKS
#define CONFIG_WIFI_CFG_MAX_NETWORKS 5
#endif

#ifndef CONFIG_WIFI_CFG_MAX_VARS
#define CONFIG_WIFI_CFG_MAX_VARS 10
#endif

#ifndef CONFIG_WIFI_CFG_DEFAULT_RETRY
#define CONFIG_WIFI_CFG_DEFAULT_RETRY 3
#endif

#ifndef CONFIG_WIFI_CFG_RETRY_INTERVAL_MS
#define CONFIG_WIFI_CFG_RETRY_INTERVAL_MS 5000
#endif

// Derive CONFIG_WIFI_CFG_ENABLE_IMPROV from transport selections
#if defined(CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE) || defined(CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL)
#ifndef CONFIG_WIFI_CFG_ENABLE_IMPROV
#define CONFIG_WIFI_CFG_ENABLE_IMPROV 1
#endif
#endif

// Convenience: BLE stack bootstrap (NimBLE/Bluedroid) is owned by this
// library when Improv BLE is enabled. When Network Provisioning BLE is
// enabled, wifi_prov_mgr owns the BLE stack instead.
#if defined(CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE)
#define WIFI_CFG_NEED_BLE 1
#endif

// True when *any* BLE-based provisioning is compiled in. Used by the
// lifecycle to decide whether to start/stop a BLE provisioning interface.
#if defined(CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE) || defined(CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE)
#define WIFI_CFG_HAS_BLE_PROVISIONING 1
#endif

/* ESP-IDF before 5.5 can time out when ESP32-C5 scans 5 GHz channels while
 * Bluetooth is active (IDFGH-15407). Keep the compatibility behavior in one
 * compile-time predicate so fixed SDKs retain full dual-band scanning. */
#if defined(CONFIG_IDF_TARGET_ESP32C5) && \
    ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 5, 0) && \
    defined(WIFI_CFG_HAS_BLE_PROVISIONING)
#define WIFI_CFG_C5_BLE_SCAN_WORKAROUND 1
#else
#define WIFI_CFG_C5_BLE_SCAN_WORKAROUND 0
#endif

/* WIFI_CFG_DEFAULT_AP_* now live in the public header: WIFI_CFG_DEFAULTS
 * expands in the caller's TU and has to be able to name them. */
#define WIFI_CFG_DEFAULT_BLE_DEVICE_NAME "ESP32-WiFi-{id}"

#ifndef CONFIG_WIFI_CFG_MAX_SCAN_RESULTS
#define CONFIG_WIFI_CFG_MAX_SCAN_RESULTS 20
#endif

#ifndef CONFIG_WIFI_CFG_HTTP_MAX_CONTENT_LEN
#define CONFIG_WIFI_CFG_HTTP_MAX_CONTENT_LEN 2048
#endif

#ifndef CONFIG_WIFI_CFG_TASK_STACK_SIZE
#define CONFIG_WIFI_CFG_TASK_STACK_SIZE 4096
#endif

#ifndef CONFIG_WIFI_CFG_TASK_PRIORITY
#define CONFIG_WIFI_CFG_TASK_PRIORITY 5
#endif

#ifndef CONFIG_WIFI_CFG_HTTP_MAX_URI_HANDLERS
#define CONFIG_WIFI_CFG_HTTP_MAX_URI_HANDLERS 32
#endif


// =============================================================================
// Constants
// =============================================================================

#define WIFI_CFG_NVS_NAMESPACE      "wifi_cfg"
#define WIFI_CFG_MAX_NETWORKS       CONFIG_WIFI_CFG_MAX_NETWORKS
#define WIFI_CFG_MAX_VARS           CONFIG_WIFI_CFG_MAX_VARS
#define WIFI_CFG_MAX_SCAN_RESULTS   CONFIG_WIFI_CFG_MAX_SCAN_RESULTS
#define WIFI_CFG_HTTP_MAX_CONTENT   CONFIG_WIFI_CFG_HTTP_MAX_CONTENT_LEN

/* Maximum JSON nesting depth accepted in a request body.
 *
 * Bounds recursion in cJSON's parser, which runs on the httpd task's 4 KB
 * stack. This is not implied by WIFI_CFG_HTTP_MAX_CONTENT: two characters buy
 * one level of nesting, so a 109-byte body reaches depth 50, which overflowed
 * the stack and rebooted an ESP32-S3 (measured, IDF 5.5.4). See
 * json_depth_within_limit() in esp_wifi_config_http.c. */
#define WIFI_CFG_JSON_MAX_DEPTH     16
#define WIFI_CFG_TASK_STACK_SIZE    CONFIG_WIFI_CFG_TASK_STACK_SIZE
#define WIFI_CFG_TASK_PRIORITY      CONFIG_WIFI_CFG_TASK_PRIORITY
#define WIFI_CFG_HTTP_MAX_HANDLERS  CONFIG_WIFI_CFG_HTTP_MAX_URI_HANDLERS

/**
 * @brief How many times one provisioning session will put the SoftAP back.
 *
 * ESP-IDF's provisioning manager forces WIFI_MODE_STA in three places, and
 * each one takes the SoftAP down with it. Reconciling is right; reconciling
 * without a ceiling is how a radio that will not come up becomes a loop that
 * never stops trying. Three is enough for the three known sites and small
 * enough to give up loudly.
 */
#define WIFI_CFG_AP_REASSERT_MAX    3
#define WIFI_CFG_QUEUE_SIZE         10

// Event bits (for sync waits)
#define WIFI_CONNECTED_BIT          BIT0
#define WIFI_FAIL_BIT               BIT1
#define WIFI_SCAN_DONE_BIT          BIT2
#define WIFI_STOPPING_BIT           BIT3

// =============================================================================
// Internal Events (sent to task queue)
// =============================================================================

typedef enum {
    WM_INT_EVT_NONE = 0,
    WM_INT_EVT_START,               // Start auto-connect
    WM_INT_EVT_STA_CONNECTED,       // STA connected to AP
    WM_INT_EVT_STA_DISCONNECTED,    // STA disconnected
    WM_INT_EVT_GOT_IP,              // Got IP address
    WM_INT_EVT_LOST_IP,             // Lost IP
    WM_INT_EVT_AP_STARTED,          // AP started
    WM_INT_EVT_AP_STOPPED,          // AP stopped
    WM_INT_EVT_AP_STA_CONN,         // Client connected to AP
    WM_INT_EVT_PROV_BLE_RESTART,    // Restart prov mgr after BLE disconnect (IDF NimBLE workaround)
    WM_INT_EVT_START_PROVISIONING,  // wifi_cfg_start_provisioning() from an app task
    WM_INT_EVT_STOP_PROVISIONING,   // wifi_cfg_stop_provisioning() from an app task
    WM_INT_EVT_STOP,                // Stop task
} wifi_cfg_internal_evt_t;

typedef struct {
    wifi_cfg_internal_evt_t type;
    union {
        struct {
            char ssid[32];
            uint8_t reason;
        } disconnect;
        struct {
            char ssid[32];
            int8_t rssi;
            uint8_t channel;
        } connected;
        struct {
            esp_netif_ip_info_t ip_info;
        } got_ip;
        uint8_t mac[6];
    } data;
} wifi_cfg_internal_msg_t;

// =============================================================================
// Internal Context
// =============================================================================

typedef struct {
    // State
    wifi_state_t state;
    bool ap_active;
    bool ble_active;                // BLE advertising currently running
    bool improv_ble_active;         // Improv BLE transport currently running
    bool improv_serial_active;      // Improv Serial transport currently running
    bool provisioning_active;       // Provisioning interfaces (AP/BLE) currently running
    uint8_t ap_reassert_count;      // Times the SoftAP has been put back up this
                                    // provisioning session (see WIFI_CFG_AP_REASSERT_MAX)
    bool connecting;                // Currently in connect sequence
    int64_t connect_time;           // Connection start time

    // Reconnect exhaustion
    uint16_t reconnect_attempt_count;  // Counter for post-connect reconnect exhaustion

    // Pending provisioning teardown (stop_provisioning_on_connect with a
    // provisioning_teardown_delay_ms). A deadline the manager task waits on,
    // like reconnect_due_tick below; only that task reads or writes it.
    bool teardown_pending;
    TickType_t teardown_due_tick;

    // HTTP handler tracking
    bool http_handlers_registered;           // Prevent double register/unregister of all handlers
    bool provisioning_handlers_registered;   // Track provisioning-specific endpoints

    // Config. In portal builds `config.default_ap` is also the live AP
    // config: init resolves it in place (NVS, else the caller's default, then
    // the per-field backfill) and wifi_cfg_set_ap_config() writes it. The
    // caller's default only matters during init, so no second copy is kept.
    wifi_cfg_config_t config;
    
    // Saved data
    wifi_network_t networks[WIFI_CFG_MAX_NETWORKS];
    size_t network_count;
    // WIFI_CFG_MAX_VARS entries, allocated only once there is a variable to
    // hold (NVS, default_vars, or the first wifi_cfg_set_var()); NULL until
    // then, and again after a factory reset. Every reader goes by var_count,
    // which is 0 whenever this is NULL.
    wifi_var_t *vars;
    size_t var_count;
    
#if WIFI_CFG_SOFTAP
    // HTTP Basic auth credentials (config.http.auth_*, else the deprecated
    // NVS override, else "admin")
    char auth_username[32];
    char auth_password[64];
#endif
    
    // ESP-IDF handles
    esp_netif_t *sta_netif;
    esp_netif_t *ap_netif;
    bool sta_netif_owned;           // true if we created it
    bool ap_netif_owned;            // true if we created it
    httpd_handle_t httpd;
    bool httpd_owned;               // true if we created it
    
    // Task & Queue
    TaskHandle_t task;
    SemaphoreHandle_t task_stopped;
    QueueHandle_t queue;
    
    // Sync
    EventGroupHandle_t event_group;
    SemaphoreHandle_t mutex;
    
    // Retry state
    int retry_count;

    // Pending auto-reconnect (scheduled, not slept on). Owned by the manager
    // task: it is the only writer of the deadline, and both fields are
    // word-sized so the odd cross-task clear is atomic. `reconnect_pending`
    // false means "no retry scheduled"; the deadline is only meaningful while
    // it is true. Compare with (int32_t)(now - due) >= 0 so tick wrap is safe.
    bool reconnect_pending;
    TickType_t reconnect_due_tick;

    //: An explicit wifi_cfg_disconnect() suppresses auto-reconnect until the
    //: next wifi_cfg_connect(). This is *runtime state*, deliberately kept out
    //: of `config`: wifi_cfg_disconnect() used to write config.auto_reconnect
    //: = false, which conflated the user's intent with a transient condition,
    //: made the field impossible to default, and never set it back -- one
    //: disconnect opted the device out of reconnection for the rest of the boot.
    bool reconnect_suppressed;
    char connected_ssid[32];        // SSID of currently connected network (empty if none)
    
} wifi_cfg_ctx_t;

// Global context
extern wifi_cfg_ctx_t *g_wifi_cfg;

// True once wifi_cfg_deinit() has begun tearing the manager down.
bool wifi_cfg_stopping(void);

// =============================================================================
// NVS Functions (esp_wifi_config_nvs.c)
// =============================================================================

esp_err_t wifi_cfg_nvs_init(void);
esp_err_t wifi_cfg_nvs_load_networks(wifi_network_t *networks, size_t max_count, size_t *count);
esp_err_t wifi_cfg_nvs_save_networks(const wifi_network_t *networks, size_t count);
esp_err_t wifi_cfg_nvs_load_vars(wifi_var_t *vars, size_t max_count, size_t *count);
esp_err_t wifi_cfg_nvs_save_vars(const wifi_var_t *vars, size_t count);
esp_err_t wifi_cfg_nvs_load_ap_config(wifi_cfg_ap_config_t *config);
esp_err_t wifi_cfg_nvs_save_ap_config(const wifi_cfg_ap_config_t *config);
// Deprecated NVS override of the HTTP Basic-auth credentials; removed in 0.6.0.
esp_err_t wifi_cfg_nvs_load_auth(char *username, size_t ulen, char *password, size_t plen);
esp_err_t wifi_cfg_nvs_factory_reset(void);

// =============================================================================
// HTTP Functions (esp_wifi_config_http.c)
// =============================================================================
//
// With CONFIG_WIFI_CFG_ENABLE_SOFTAP off, esp_wifi_config_http.c and
// esp_wifi_config_dns.c are not compiled at all. Rather than thread #ifdefs
// through the orchestration in esp_wifi_config.c -- which is where the
// provisioning state machine lives and is the last place that wants more
// conditional compilation -- the entry points become inline no-ops here. The
// caller keeps its shape, the compiler folds the calls away, and a call site
// that gets added later needs no maintenance.

#if WIFI_CFG_SOFTAP
esp_err_t wifi_cfg_http_init(void);
esp_err_t wifi_cfg_http_unregister_handlers(void);
esp_err_t wifi_cfg_http_deinit(void);
#else
static inline esp_err_t wifi_cfg_http_init(void) { return ESP_ERR_NOT_SUPPORTED; }
static inline esp_err_t wifi_cfg_http_unregister_handlers(void) { return ESP_OK; }
static inline esp_err_t wifi_cfg_http_deinit(void) { return ESP_OK; }
#endif

// =============================================================================
// Internal Functions
// =============================================================================

// Send event to task queue (from event handlers or other contexts)
void wifi_cfg_send_event(wifi_cfg_internal_evt_t type);
void wifi_cfg_send_event_data(const wifi_cfg_internal_msg_t *event);

// Start connect sequence (non-blocking, called from task)
void wifi_cfg_start_connect_sequence(void);

// Exponential reconnect backoff, shared by the retry paths in
// esp_wifi_config.c and esp_wifi_config_network.c.
uint32_t wifi_cfg_calc_backoff_delay(int retry);

// Human-readable auth mode string (REST /api/scan + CLI `wifi scan`).
const char *wifi_cfg_auth_str(wifi_auth_mode_t auth);

// Which of a new or an already-saved SSID wifi_cfg_store_network() accepts.
typedef enum {
    WIFI_CFG_STORE_ADD,     // new SSID only, else ESP_ERR_INVALID_STATE
    WIFI_CFG_STORE_UPDATE,  // saved SSID only, else ESP_ERR_NOT_FOUND
    WIFI_CFG_STORE_UPSERT,  // either
} wifi_cfg_store_mode_t;

// The one write path behind wifi_cfg_add_network(), _update_network() and
// wifi_cfg_upsert_network(). Posts NETWORK_ADDED or NETWORK_UPDATED.
esp_err_t wifi_cfg_store_network(const wifi_network_t *network, wifi_cfg_store_mode_t mode);

// Add the network, or replace the saved one with the same SSID, in one locked
// pass.
static inline esp_err_t wifi_cfg_upsert_network(const wifi_network_t *network)
{
    return wifi_cfg_store_network(network, WIFI_CFG_STORE_UPSERT);
}

/**
 * @brief Put the SoftAP back if something else took it down.
 *
 * ESP-IDF's wifi_prov_mgr calls esp_wifi_set_mode(WIFI_MODE_STA) in three
 * places -- when provisioning starts (manager.c:1587), when credentials
 * arrive (:1303, via the BLE scheme's wifi_mode), and when provisioning
 * stops (:606, "irrespective of whether provisioning was completed"). Each
 * drops the SoftAP the library started, and the manager has no way to know
 * one was meant to stay up. This library is the only layer that knows both
 * are running, so reconciling is its job.
 *
 * A no-op unless enable_ap is set, provisioning is running, and the AP
 * interface is actually gone -- so it is safe to call speculatively, and
 * safe to call from the AP_STOP path without chasing the library's own
 * teardown. Bounded by WIFI_CFG_AP_REASSERT_MAX per session.
 *
 * @param why Short phrase naming what took it down, for the log line.
 */
#if WIFI_CFG_SOFTAP
esp_err_t wifi_cfg_ap_reassert(const char *why);
#else
static inline esp_err_t wifi_cfg_ap_reassert(const char *why) { (void)why; return ESP_OK; }
#endif

// =============================================================================
// Provisioning Orchestration
// =============================================================================

// Start all enabled provisioning interfaces (AP + BLE) per config. Manager
// task context only; the public wifi_cfg_start_provisioning() posts
// WM_INT_EVT_START_PROVISIONING to get here.
void wifi_cfg_prov_orchestrate_start(void);

// Stop all provisioning interfaces, transition HTTP per post-prov mode.
// Manager task context only, as above.
void wifi_cfg_prov_orchestrate_stop(void);


// =============================================================================
// HTTP Handler Registration
// =============================================================================

#if WIFI_CFG_SOFTAP
// Register/unregister API handlers (scan, networks, connect, etc.)
esp_err_t wifi_cfg_http_register_api_handlers(void);

// Register/unregister only the provisioning-specific HTTP handlers
// (captive portal detection, simple page, WebUI routes)
esp_err_t wifi_cfg_http_register_provisioning_handlers(void);
esp_err_t wifi_cfg_http_unregister_provisioning_handlers(void);

// Transition HTTP to post-provisioning mode
void wifi_cfg_http_transition_post_prov(wifi_http_post_prov_mode_t mode);
#else
static inline esp_err_t wifi_cfg_http_register_api_handlers(void) { return ESP_ERR_NOT_SUPPORTED; }
static inline esp_err_t wifi_cfg_http_register_provisioning_handlers(void) { return ESP_ERR_NOT_SUPPORTED; }
static inline esp_err_t wifi_cfg_http_unregister_provisioning_handlers(void) { return ESP_OK; }
static inline void wifi_cfg_http_transition_post_prov(wifi_http_post_prov_mode_t mode) { (void)mode; }
#endif

// =============================================================================
// Event Dispatch (esp_wifi_config_event.c)
// =============================================================================

/**
 * Deliver @p event to every matching subscriber, synchronously, on the calling
 * task. Returns as soon as the last handler returns; there is no queue and no
 * copy, so @p data only needs to stay alive for the duration of the call.
 */
void wifi_cfg_event_post(wifi_cfg_event_t event, const void *data, size_t len);

// =============================================================================
// DNS Server (esp_wifi_config_dns.c) - Captive Portal
// =============================================================================

#if WIFI_CFG_SOFTAP
esp_err_t wifi_cfg_dns_start(void);
esp_err_t wifi_cfg_dns_stop(void);
#else
static inline esp_err_t wifi_cfg_dns_start(void) { return ESP_ERR_NOT_SUPPORTED; }
static inline esp_err_t wifi_cfg_dns_stop(void) { return ESP_OK; }
#endif

// =============================================================================
// AP Functions (esp_wifi_config_ap.c)
// =============================================================================

void wifi_cfg_expand_template(const char *tmpl, char *output, size_t max_len);

// =============================================================================
// CLI Functions (esp_wifi_config_cli.c)
// =============================================================================

esp_err_t wifi_cfg_cli_init(void);

// =============================================================================
// Web UI Functions (esp_wifi_config_webui.c)
// =============================================================================

esp_err_t wifi_cfg_webui_init(httpd_handle_t httpd);

// =============================================================================
// BLE Functions (esp_wifi_config_ble.c — Improv host shim)
//
// These delegate to wifi_cfg_ble_backend_* in the NimBLE/Bluedroid backend
// when CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE is set. They are no-ops in builds
// where Improv BLE is disabled.
// =============================================================================

esp_err_t wifi_cfg_ble_init(void);
esp_err_t wifi_cfg_ble_deinit(void);
esp_err_t wifi_cfg_ble_start(void);
esp_err_t wifi_cfg_ble_stop(void);

// =============================================================================
// Network Provisioning (esp_wifi_config_prov_ble.c)
// =============================================================================

esp_err_t wifi_cfg_prov_init(void);
esp_err_t wifi_cfg_prov_deinit(void);
esp_err_t wifi_cfg_prov_start(void);
esp_err_t wifi_cfg_prov_stop(void);

// Validate provisioning config before initialization. Called from
// wifi_cfg_init(). Catches misconfiguration (e.g. Security 2 without
// salt/verifier, oversized manufacturer data) at boot rather than at
// provisioning time.
esp_err_t wifi_cfg_prov_validate(const wifi_cfg_prov_config_t *prov);

// =============================================================================
// Utility Functions
// =============================================================================

// Convert RSSI to quality percentage (0-100)
static inline uint8_t rssi_to_quality(int8_t rssi) {
    if (rssi <= -100) return 0;
    if (rssi >= -50) return 100;
    return (uint8_t)(2 * (rssi + 100));
}

// Lock/unlock context. Defined once in esp_wifi_config.c: as `static inline`
// here, -Os emitted an out-of-line copy of each in every file that used it.
void wifi_cfg_lock(void);
void wifi_cfg_unlock(void);

#ifdef __cplusplus
}
#endif
