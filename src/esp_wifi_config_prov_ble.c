/**
 * @file esp_wifi_config_prov_ble.c
 * @brief ESP-IDF Network/Wi-Fi Provisioning backend (BLE scheme)
 *
 * Wraps Espressif's wifi_provisioning manager so the library's higher-level
 * lifecycle (provisioning_mode, retry/backoff, multi-network store, custom
 * variables, post-provisioning HTTP behaviour) drives a stock, audited
 * provisioning protocol instead of a hand-rolled JSON-over-GATT service.
 *
 * Custom protocomm endpoints (registered automatically):
 *
 *   - "esp-wifi-config-version"       — JSON: library/IDF/firmware versions
 *   - "esp-wifi-config-capabilities"  — JSON: enabled features
 *   - "esp-wifi-config-vars"          — JSON: read/write the variable store
 *   - "esp-wifi-config-network-policy"— JSON: provisioning_mode, retries
 *
 * Additional endpoints may be supplied through
 * wifi_cfg_prov_config_t.custom_endpoints — they are created before
 * wifi_prov_mgr_start_provisioning() and their handlers are registered
 * afterwards, matching the ESP-IDF ordering requirement.
 *
 * Lifecycle
 * ---------
 * The library always calls wifi_prov_mgr_disable_auto_stop(), so the manager
 * never tears itself down implicitly. Stop is driven from
 * wifi_cfg_prov_orchestrate_stop() (library lifecycle) or from
 * wifi_cfg_prov_stop() directly. `cleanup_delay_ms` controls the grace
 * window the manager honours between a stop request and protocomm
 * shutdown — useful for letting custom-endpoint exchanges complete after
 * Wi-Fi credentials are accepted.
 *
 * IDF version notes
 * -----------------
 * On ESP-IDF 5.x the includes are the in-tree wifi_provisioning component
 * (`wifi_provisioning/manager.h`, `wifi_provisioning/scheme_ble.h`).
 *
 * On ESP-IDF 6.x the in-tree component is being retired in favour of the
 * external `espressif/network_provisioning` managed component, which has
 * the same shape but renamed types/functions (`network_prov_mgr_*`,
 * `wifi_prov_scheme_ble` -> `network_prov_scheme_ble`). The compatibility
 * macros below isolate the rename so the rest of the file is version-clean.
 * See MIGRATION.md for the recommended idf_component.yml change.
 */

#include "esp_wifi_config_build.h"

#if defined(CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING) && \
    defined(CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE)

#include "esp_wifi_config_priv.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_app_desc.h"
#include "esp_bt.h"
#include "esp_coexist.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "protocomm_ble.h"
#include "cJSON.h"
#include <string.h>

/*
 * ESP-IDF 5.5.3 NimBLE host flow-control regression (IDFGH-17350).
 *
 * On 5.5.3 the prov-scan Wi-Fi scan trips a NimBLE host flow-control stall
 * and drops the BLE link mid-scan, so clients never receive the network
 * list. The fix is to set CONFIG_BT_NIMBLE_HS_FLOW_CTRL=n in the consuming
 * firmware's sdkconfig.defaults, or to build against 5.5.4+ (fixed there).
 *
 * No target check is needed: CONFIG_BT_NIMBLE_HS_FLOW_CTRL is `default y`
 * only on IDF_TARGET_ESP32 and `default n` elsewhere, so this guard trips
 * on exactly the broken configuration and is silent on every other target
 * and IDF version. See the README "ESP-IDF 5.5.3" section.
 */
#if defined(CONFIG_BT_NIMBLE_ENABLED) && \
    ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(5, 5, 3) && \
    defined(CONFIG_BT_NIMBLE_HS_FLOW_CTRL)
#error "esp_wifi_config: ESP-IDF 5.5.3 NimBLE flow-control regression (IDFGH-17350) drops the BLE link during prov-scan on ESP32. Set CONFIG_BT_NIMBLE_HS_FLOW_CTRL=n in your sdkconfig.defaults, or build against ESP-IDF 5.5.4+. See the README 'ESP-IDF 5.5.3' section."
#endif

#if __has_include("network_provisioning/manager.h")
#define WIFI_CFG_USE_NETWORK_PROV 1
// Arduino also bundles this managed component on IDF 5.5.
#  include "network_provisioning/manager.h"
#  include "network_provisioning/scheme_ble.h"
#  define WIFI_PROV_EVENT_HANDLER_T      network_prov_event_handler_t
#  define WIFI_PROV_SECURITY2_PARAMS_T   network_prov_security2_params_t
#  define WIFI_PROV_MGR_INIT             network_prov_mgr_init
#  define WIFI_PROV_MGR_DEINIT           network_prov_mgr_deinit
#  define WIFI_PROV_MGR_CONFIG_T         network_prov_mgr_config_t
#  define WIFI_PROV_MGR_START            network_prov_mgr_start_provisioning
#  define WIFI_PROV_MGR_STOP             network_prov_mgr_stop_provisioning
#  define WIFI_PROV_MGR_IS_PROVISIONED   network_prov_mgr_is_wifi_provisioned
#  define WIFI_PROV_MGR_RESET_PROV       network_prov_mgr_reset_wifi_provisioning
#  define WIFI_PROV_MGR_RESET_SM         network_prov_mgr_reset_wifi_sm_state_for_reprovision
#  define WIFI_PROV_MGR_ENDPOINT_CREATE  network_prov_mgr_endpoint_create
#  define WIFI_PROV_MGR_ENDPOINT_REGISTER network_prov_mgr_endpoint_register
#  define WIFI_PROV_MGR_DISABLE_AUTO_STOP network_prov_mgr_disable_auto_stop
#  define WIFI_PROV_MGR_SET_APP_INFO     network_prov_mgr_set_app_info
#  define WIFI_PROV_SCHEME_BLE           network_prov_scheme_ble
#  define WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID network_prov_scheme_ble_set_service_uuid
#  define WIFI_PROV_SCHEME_BLE_SET_MFG_DATA     network_prov_scheme_ble_set_mfg_data
#  define WIFI_PROV_EVENT_BASE           NETWORK_PROV_EVENT
#  define WIFI_PROV_EVT_INIT             NETWORK_PROV_INIT
#  define WIFI_PROV_EVT_START            NETWORK_PROV_START
#  define WIFI_PROV_EVT_END              NETWORK_PROV_END
#  define WIFI_PROV_EVT_CRED_RECV        NETWORK_PROV_WIFI_CRED_RECV
#  define WIFI_PROV_EVT_CRED_FAIL        NETWORK_PROV_WIFI_CRED_FAIL
#  define WIFI_PROV_EVT_CRED_SUCCESS     NETWORK_PROV_WIFI_CRED_SUCCESS
#  define WIFI_PROV_EVT_DEINIT           NETWORK_PROV_DEINIT
#  define WIFI_PROV_SECURITY_T           network_prov_security_t
#  define WIFI_PROV_SECURITY_0 ((WIFI_PROV_SECURITY_T)0)
#  define WIFI_PROV_SECURITY_1 ((WIFI_PROV_SECURITY_T)1)
#  define WIFI_PROV_SECURITY_2 ((WIFI_PROV_SECURITY_T)2)
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BTDM NETWORK_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BLE  NETWORK_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BLE
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BT   NETWORK_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BT
#  define WIFI_PROV_SCHEME_EVT_HANDLER_NONE      NETWORK_PROV_EVENT_HANDLER_NONE
#  define WIFI_PROV_FAIL_REASON_T        network_prov_wifi_sta_fail_reason_t
#  define WIFI_PROV_STA_AUTH_ERROR       NETWORK_PROV_WIFI_STA_AUTH_ERROR
#else
// IDF 5.x in-tree wifi_provisioning component.
#  include "wifi_provisioning/manager.h"
#  include "wifi_provisioning/scheme_ble.h"
#  define WIFI_PROV_EVENT_HANDLER_T      wifi_prov_event_handler_t
#  define WIFI_PROV_SECURITY2_PARAMS_T   wifi_prov_security2_params_t
#  define WIFI_PROV_MGR_INIT             wifi_prov_mgr_init
#  define WIFI_PROV_MGR_DEINIT           wifi_prov_mgr_deinit
#  define WIFI_PROV_MGR_CONFIG_T         wifi_prov_mgr_config_t
#  define WIFI_PROV_MGR_START            wifi_prov_mgr_start_provisioning
#  define WIFI_PROV_MGR_STOP             wifi_prov_mgr_stop_provisioning
#  define WIFI_PROV_MGR_IS_PROVISIONED   wifi_prov_mgr_is_provisioned
#  define WIFI_PROV_MGR_RESET_PROV       wifi_prov_mgr_reset_provisioning
#  define WIFI_PROV_MGR_RESET_SM         wifi_prov_mgr_reset_sm_state_for_reprovision
#  define WIFI_PROV_MGR_ENDPOINT_CREATE  wifi_prov_mgr_endpoint_create
#  define WIFI_PROV_MGR_ENDPOINT_REGISTER wifi_prov_mgr_endpoint_register
#  define WIFI_PROV_MGR_DISABLE_AUTO_STOP wifi_prov_mgr_disable_auto_stop
#  define WIFI_PROV_MGR_KEEP_BLE_ON      wifi_prov_mgr_keep_ble_on
#  define WIFI_PROV_MGR_SET_APP_INFO     wifi_prov_mgr_set_app_info
#  define WIFI_PROV_SCHEME_BLE           wifi_prov_scheme_ble
#  define WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID wifi_prov_scheme_ble_set_service_uuid
#  define WIFI_PROV_SCHEME_BLE_SET_MFG_DATA     wifi_prov_scheme_ble_set_mfg_data
#  define WIFI_PROV_SCHEME_BLE_SET_RANDOM_ADDR  wifi_prov_scheme_ble_set_random_addr
#  define WIFI_PROV_EVENT_BASE           WIFI_PROV_EVENT
#  define WIFI_PROV_EVT_INIT             WIFI_PROV_INIT
#  define WIFI_PROV_EVT_START            WIFI_PROV_START
#  define WIFI_PROV_EVT_END              WIFI_PROV_END
#  define WIFI_PROV_EVT_CRED_RECV        WIFI_PROV_CRED_RECV
#  define WIFI_PROV_EVT_CRED_FAIL        WIFI_PROV_CRED_FAIL
#  define WIFI_PROV_EVT_CRED_SUCCESS     WIFI_PROV_CRED_SUCCESS
#  define WIFI_PROV_EVT_DEINIT           WIFI_PROV_DEINIT
#  define WIFI_PROV_SECURITY_T           wifi_prov_security_t
#  define WIFI_PROV_SECURITY_0 ((WIFI_PROV_SECURITY_T)0)
#  define WIFI_PROV_SECURITY_1 ((WIFI_PROV_SECURITY_T)1)
#  define WIFI_PROV_SECURITY_2 ((WIFI_PROV_SECURITY_T)2)
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BTDM WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BTDM
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BLE  WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BLE
#  define WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BT   WIFI_PROV_SCHEME_BLE_EVENT_HANDLER_FREE_BT
#  define WIFI_PROV_SCHEME_EVT_HANDLER_NONE      WIFI_PROV_EVENT_HANDLER_NONE
#  define WIFI_PROV_FAIL_REASON_T        wifi_prov_sta_fail_reason_t
#  define WIFI_PROV_STA_AUTH_ERROR       WIFI_PROV_STA_AUTH_ERROR
#endif

static const char *TAG = "wifi_cfg_prov";

// =============================================================================
// State
// =============================================================================

static bool s_prov_initialized = false;     // wifi_prov_mgr_init has been called
static bool s_prov_active      = false;     // wifi_prov_mgr_start_provisioning succeeded
static int  s_failed_attempts  = 0;         // counted across CRED_FAIL events
static bool s_coex_pref_set    = false;     // tracks whether we biased coex toward BT
#if WIFI_CFG_C5_BLE_SCAN_WORKAROUND
static bool             s_c5_band_mode_limited = false;
static wifi_band_mode_t s_c5_saved_band_mode;
#endif
/* Credentials are only durable after the provisioning manager reports that
 * they connected successfully. Persisting at CRED_RECV made a typo or an
 * unavailable SSID part of the reconnect list before it had been validated. */
static wifi_network_t s_pending_network;
static bool           s_pending_network_valid = false;
#ifdef ARDUINO_ARCH_ESP32
// Arduino's WiFiGeneric owns manager deinit on NETWORK_PROV_END. A caller
// ending the library must wait for its DEINIT event rather than race it.
static SemaphoreHandle_t s_prov_stopped;
#endif

// IDF 5.5.3 NimBLE workaround state — see on_protocomm_ble_disconnect().
static bool     s_creds_received  = false;  // set in WIFI_PROV_EVT_CRED_RECV
static bool     s_restart_pending = false;  // restart queued, waiting for END
static bool     s_explicit_stop   = false;  // app-driven stop, not a bug recovery
static bool     s_disconnect_handler_registered = false;
static uint32_t s_restart_count   = 0;      // diagnostic: how many bug recoveries

// Reboot-on-success backstop. Started in WIFI_PROV_EVT_CRED_SUCCESS;
// restarts the device if the BLE client never disconnects cleanly. The
// timer only posts to this private base; the restart itself runs in
// reboot_event_handler() on the default event loop.
static esp_timer_handle_t s_reboot_timer = NULL;
static ESP_EVENT_DEFINE_BASE(WIFI_CFG_PROV_REBOOT_EVENT);

// =============================================================================
// Resolve helpers (config → effective value with Kconfig fallback)
// =============================================================================

static const char *resolve_device_name_template(void)
{
    if (g_wifi_cfg && g_wifi_cfg->config.prov_ble.device_name && g_wifi_cfg->config.prov_ble.device_name[0]) {
        return g_wifi_cfg->config.prov_ble.device_name;
    }
    return "PROV_{id}";
}

static const char *resolve_pop(void)
{
    // NULL or empty string both mean "no PoP".
    if (g_wifi_cfg && g_wifi_cfg->config.prov_ble.pop && g_wifi_cfg->config.prov_ble.pop[0]) {
        return g_wifi_cfg->config.prov_ble.pop;
    }
    return NULL;
}

// Note: the Security 2 (SRP6a) username is supplied by the *client*
// during the handshake and never flows into wifi_prov_mgr from the
// device side. The salt and verifier baked into firmware were derived
// from a username+password pair offline; the client must use the same
// username when re-deriving its proof. The `security2_username` field
// on wifi_cfg_prov_config_t is kept as metadata so applications can
// surface the expected username through their own UI/endpoints.

static WIFI_PROV_SECURITY_T resolve_security(void)
{
    wifi_cfg_prov_security_t want = WIFI_CFG_PROV_SECURITY_DEFAULT;
    if (g_wifi_cfg) want = g_wifi_cfg->config.prov_ble.security;

    switch (want) {
        case WIFI_CFG_PROV_SECURITY_0: return WIFI_PROV_SECURITY_0;
        case WIFI_CFG_PROV_SECURITY_2: return WIFI_PROV_SECURITY_2;
        case WIFI_CFG_PROV_SECURITY_1:
        case WIFI_CFG_PROV_SECURITY_DEFAULT:
        default:                       return WIFI_PROV_SECURITY_1;
    }
}

#if WIFI_CFG_ARDUINO_NIMBLE
#include "esp_wifi_config_nimble_arduino.h"
#undef WIFI_PROV_SCHEME_BLE
#undef WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID
#undef WIFI_PROV_SCHEME_BLE_SET_MFG_DATA
#define WIFI_PROV_SCHEME_BLE wifi_cfg_nimble_prov_scheme
#define WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID wifi_cfg_nimble_prov_set_uuid
#define WIFI_PROV_SCHEME_BLE_SET_MFG_DATA wifi_cfg_nimble_prov_set_mfg_data
#define WIFI_CFG_PROV_TRANSPORT_EVENT WIFI_CFG_NIMBLE_PROV_EVENT
#else
#define WIFI_CFG_PROV_TRANSPORT_EVENT PROTOCOMM_TRANSPORT_BLE_EVENT
#endif

// Map memory_policy enum to a wifi_prov_event_handler_t. If the BT
// controller is already enabled at start time we assume the application
// owns the stack and override to KEEP_ALL — freeing memory underneath an
// active host would fault.
static WIFI_PROV_EVENT_HANDLER_T resolve_scheme_event_handler(void)
{
#if WIFI_CFG_ARDUINO_NIMBLE
    // NimBLE-Arduino releases its host allocations at stop. Retain the BLE
    // controller reservation so provisioning can restart without a reboot.
    // Its init already releases Classic BT memory on ESP32.
    if (g_wifi_cfg && g_wifi_cfg->config.prov_ble.memory_policy != WIFI_CFG_PROV_MEM_KEEP_ALL) {
        ESP_LOGW(TAG, "NimBLE-Arduino retains BLE controller memory for restart; host heap is freed on stop");
    }
    WIFI_PROV_EVENT_HANDLER_T h = WIFI_PROV_SCHEME_EVT_HANDLER_NONE;
    return h;
#else
    wifi_cfg_prov_memory_policy_t policy = WIFI_CFG_PROV_MEM_FREE_BTDM;
    if (g_wifi_cfg) policy = g_wifi_cfg->config.prov_ble.memory_policy;

    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED &&
        policy != WIFI_CFG_PROV_MEM_KEEP_ALL) {
        ESP_LOGW(TAG, "BT controller already enabled; forcing memory_policy=KEEP_ALL");
        policy = WIFI_CFG_PROV_MEM_KEEP_ALL;
    }

    // The BLE-disconnect restart workaround tears the prov manager down and
    // brings it back up *without a reboot*. Freeing the BT/BTDM controller
    // memory on stop (FREE_BTDM/FREE_BT/FREE_BLE) makes that re-init
    // impossible — the controller init fails with 0x103 and BLE is dead until
    // the next reboot. So whenever the workaround can fire, the controller
    // memory must stay resident. (On a successful provision the device
    // reboots anyway, which reclaims the memory.)
    if (g_wifi_cfg && !g_wifi_cfg->config.prov_ble.disable_disconnect_restart &&
        policy != WIFI_CFG_PROV_MEM_KEEP_ALL) {
        ESP_LOGW(TAG, "disconnect-restart workaround active; forcing memory_policy=KEEP_ALL "
                      "(set prov_ble.disable_disconnect_restart=true to free BT memory instead)");
        policy = WIFI_CFG_PROV_MEM_KEEP_ALL;
    }

    switch (policy) {
        case WIFI_CFG_PROV_MEM_FREE_BLE: {
            WIFI_PROV_EVENT_HANDLER_T h = WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BLE;
            return h;
        }
        case WIFI_CFG_PROV_MEM_FREE_BT: {
            WIFI_PROV_EVENT_HANDLER_T h = WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BT;
            return h;
        }
        case WIFI_CFG_PROV_MEM_KEEP_ALL: {
            WIFI_PROV_EVENT_HANDLER_T h = WIFI_PROV_SCHEME_EVT_HANDLER_NONE;
            return h;
        }
        case WIFI_CFG_PROV_MEM_FREE_BTDM:
        default: {
            WIFI_PROV_EVENT_HANDLER_T h = WIFI_PROV_SCHEME_BLE_HANDLER_FREE_BTDM;
            return h;
        }
    }
#endif
}

// =============================================================================
// Init-time validation
// =============================================================================

esp_err_t wifi_cfg_prov_validate(const wifi_cfg_prov_config_t *prov)
{
    if (!prov) return ESP_OK;

    // Each message exists only in a build that turned its version off.
    wifi_cfg_prov_security_t security = prov->security;
#ifndef CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_0
    if (security == WIFI_CFG_PROV_SECURITY_0) {
        ESP_LOGE(TAG, "Security 0 needs CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_0=y");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
#ifndef CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1
    if (security == WIFI_CFG_PROV_SECURITY_DEFAULT || security == WIFI_CFG_PROV_SECURITY_1) {
        ESP_LOGE(TAG, "Security 1 needs CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1=y");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
#ifndef CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_2
    if (security == WIFI_CFG_PROV_SECURITY_2) {
        ESP_LOGE(TAG, "Security 2 needs CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_2=y");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
    (void)security;
#ifdef WIFI_CFG_USE_NETWORK_PROV
    // The managed component bundled with Arduino has no connection-count field.
    if (prov->wifi_conn_attempts != 0 || prov->random_addr || prov->keep_ble_on_after_stop)
        return ESP_ERR_NOT_SUPPORTED;
#endif

    // Security 2 needs a salt + verifier; we don't silently fall back.
    // DEFAULT resolves to Security 1, so only an explicit Security 2 needs
    // these checks.
    if (prov->security == WIFI_CFG_PROV_SECURITY_2) {
        bool have_salt     = prov->security2_salt && prov->security2_salt_len > 0;
        bool have_verifier = prov->security2_verifier && prov->security2_verifier_len > 0;
        if (!have_salt || !have_verifier) {
            ESP_LOGE(TAG, "Security 2 selected but salt/verifier missing — "
                          "derive them offline with wifi_prov_sec2_get_salt_and_verifier() "
                          "and pass them through wifi_cfg_prov_config_t.");
            return ESP_ERR_INVALID_ARG;
        }
    }

    // Manufacturer data must fit alongside the device name in the
    // 31-byte BLE scan response. The IDF rule is:
    //   (mfg_data_len + 2) < 31 - (name_len + 2)
    // We can't know the runtime-expanded name length cheaply here, but
    // we can reject obviously oversized payloads.
    if (prov->manufacturer_data_len > 25) {
        ESP_LOGE(TAG, "manufacturer_data_len=%zu exceeds BLE scan-response budget",
                 prov->manufacturer_data_len);
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

// =============================================================================
// Custom protocomm endpoints
// =============================================================================
//
// Each endpoint receives a request buffer (raw bytes from the provisioning
// client) and must allocate the response buffer with malloc; protocomm
// frees it via free(). All four endpoints exchange small JSON payloads.

#define PROV_ENDPOINT_VERSION       "esp-wifi-config-version"
#define PROV_ENDPOINT_CAPABILITIES  "esp-wifi-config-capabilities"
#define PROV_ENDPOINT_VARS          "esp-wifi-config-vars"
#define PROV_ENDPOINT_NETWORK_POLICY "esp-wifi-config-network-policy"
#define PROV_ENDPOINT_NETWORK_INFO  "esp-wifi-config-network-info"

#define PROV_LIB_VERSION_STRING     "esp_wifi_config 0.5.0"

/*
 * wifi_prov_mgr_endpoint_create() and _register() both return esp_err_t, and
 * both used to be called for effect. The failure that hid behind that: an
 * endpoint registered but never created has a handler and no GATT
 * characteristic, so it is unreachable while looking present in the source.
 * Nothing logged, because registering a handler succeeds whether or not a
 * characteristic exists to reach it — only the create can tell.
 *
 * Neither failure is worth aborting provisioning over; a device that offers
 * four of five custom endpoints is more useful than one that refuses to
 * provision. Logging is the point.
 */
static void endpoint_create_checked(const char *name)
{
    esp_err_t err = WIFI_PROV_MGR_ENDPOINT_CREATE(name);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "endpoint '%s' not created (%s); its handler will be "
                      "unreachable", name, esp_err_to_name(err));
    }
}

static void endpoint_register_checked(const char *name,
                                      protocomm_req_handler_t handler,
                                      void *user_ctx)
{
    esp_err_t err = WIFI_PROV_MGR_ENDPOINT_REGISTER(name, handler, user_ctx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "endpoint '%s' handler not registered (%s)",
                 name, esp_err_to_name(err));
    }
}

static esp_err_t make_json_response(cJSON *doc, uint8_t **out, ssize_t *out_len)
{
    char *str = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    if (!str) return ESP_ERR_NO_MEM;

    size_t len = strlen(str);
    *out = (uint8_t *)str;
    *out_len = (ssize_t)len;
    return ESP_OK;
}

static esp_err_t version_endpoint(uint32_t session_id, const uint8_t *inbuf, ssize_t inlen,
                                   uint8_t **outbuf, ssize_t *outlen, void *priv)
{
    (void)session_id; (void)inbuf; (void)inlen; (void)priv;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "lib", PROV_LIB_VERSION_STRING);
    cJSON_AddStringToObject(root, "idf", IDF_VER);

    // esp_app_get_description() returns the linker-provided descriptor and
    // never NULL, so no null check is needed here.
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(root, "app", app->project_name);
    cJSON_AddStringToObject(root, "fw_version", app->version);
    cJSON_AddStringToObject(root, "compile_time", app->time);

    if (g_wifi_cfg && g_wifi_cfg->config.prov_ble.firmware_version) {
        cJSON_AddStringToObject(root, "firmware_version",
                                g_wifi_cfg->config.prov_ble.firmware_version);
    }

    // The build target ("esp32", "esp32s3", ...) is the chip this image runs on.
    cJSON_AddStringToObject(root, "chip", CONFIG_IDF_TARGET);
    return make_json_response(root, outbuf, outlen);
}

// Returns the station's assigned network details once connected. Called by the
// client immediately after a successful provision() to surface the device's
// IP/gateway/etc. without an extra HTTP round-trip over Wi-Fi.
//
// IP_EVENT_STA_GOT_IP can lag WIFI_PROV_EVT_CRED_SUCCESS by a beat, so before
// the address is assigned this returns {"connected": false} — the client polls
// a couple of times until "connected" is true (or gives up; the field is
// best-effort). This must be reached while the BLE link is still up: on success
// the device reboots once the client disconnects, or after a ~15 s backstop
// (see WIFI_PROV_EVT_CRED_SUCCESS handler), so the client fetches this first.
static esp_err_t network_info_endpoint(uint32_t session_id, const uint8_t *inbuf, ssize_t inlen,
                                       uint8_t **outbuf, ssize_t *outlen, void *priv)
{
    (void)session_id; (void)inbuf; (void)inlen; (void)priv;

    cJSON *root = cJSON_CreateObject();

    wifi_status_t status;
    if (wifi_cfg_get_status(&status) != ESP_OK ||
        status.state != WIFI_STATE_CONNECTED) {
        cJSON_AddBoolToObject(root, "connected", false);
        return make_json_response(root, outbuf, outlen);
    }

    char bssid[18];
    snprintf(bssid, sizeof(bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
             status.bssid[0], status.bssid[1], status.bssid[2],
             status.bssid[3], status.bssid[4], status.bssid[5]);

    cJSON_AddBoolToObject(root,   "connected", true);
    cJSON_AddStringToObject(root, "ssid",      status.ssid);
    cJSON_AddStringToObject(root, "ip",        status.ip);
    cJSON_AddStringToObject(root, "netmask",   status.netmask);
    cJSON_AddStringToObject(root, "gateway",   status.gateway);
    cJSON_AddStringToObject(root, "dns",       status.dns);
    cJSON_AddStringToObject(root, "mac",       status.mac);
    cJSON_AddStringToObject(root, "bssid",     bssid);
    cJSON_AddStringToObject(root, "hostname",  status.hostname);
    cJSON_AddNumberToObject(root, "rssi",      status.rssi);
    cJSON_AddNumberToObject(root, "quality",   status.quality);
    cJSON_AddNumberToObject(root, "channel",   status.channel);
    cJSON_AddNumberToObject(root, "uptime_ms", status.uptime_ms);

    return make_json_response(root, outbuf, outlen);
}

static esp_err_t capabilities_endpoint(uint32_t session_id, const uint8_t *inbuf, ssize_t inlen,
                                        uint8_t **outbuf, ssize_t *outlen, void *priv)
{
    (void)session_id; (void)inbuf; (void)inlen; (void)priv;

    cJSON *root = cJSON_CreateObject();
    cJSON *caps = cJSON_AddArrayToObject(root, "capabilities");
    cJSON_AddItemToArray(caps, cJSON_CreateString("multi-network"));
    cJSON_AddItemToArray(caps, cJSON_CreateString("custom-vars"));
#ifdef CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL
    cJSON_AddItemToArray(caps, cJSON_CreateString("improv-serial"));
#endif
#ifdef CONFIG_WIFI_CFG_ENABLE_WEBUI
    cJSON_AddItemToArray(caps, cJSON_CreateString("webui"));
#endif
#ifdef CONFIG_WIFI_CFG_ENABLE_CLI
    cJSON_AddItemToArray(caps, cJSON_CreateString("cli"));
#endif
    if (g_wifi_cfg && g_wifi_cfg->config.enable_ap) {
        cJSON_AddItemToArray(caps, cJSON_CreateString("softap"));
    }

    cJSON_AddNumberToObject(root, "max_networks", WIFI_CFG_MAX_NETWORKS);
    cJSON_AddNumberToObject(root, "max_vars",     WIFI_CFG_MAX_VARS);
    return make_json_response(root, outbuf, outlen);
}

static esp_err_t vars_endpoint(uint32_t session_id, const uint8_t *inbuf, ssize_t inlen,
                                uint8_t **outbuf, ssize_t *outlen, void *priv)
{
    (void)session_id; (void)priv;

    if (!inbuf || inlen <= 0) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "error", "empty_request");
        return make_json_response(root, outbuf, outlen);
    }

    cJSON *req = cJSON_ParseWithLength((const char *)inbuf, inlen);
    if (!req) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "error", "bad_json");
        return make_json_response(root, outbuf, outlen);
    }

    const char *op = cJSON_GetStringValue(cJSON_GetObjectItem(req, "op"));
    cJSON *resp = cJSON_CreateObject();

    if (!op || strcmp(op, "list") == 0) {
        cJSON *arr = cJSON_AddArrayToObject(resp, "vars");
        wifi_cfg_lock();
        if (g_wifi_cfg) {
            for (size_t i = 0; i < g_wifi_cfg->var_count; i++) {
                cJSON *item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "k", g_wifi_cfg->vars[i].key);
                cJSON_AddStringToObject(item, "v", g_wifi_cfg->vars[i].value);
                cJSON_AddItemToArray(arr, item);
            }
        }
        wifi_cfg_unlock();
    } else if (strcmp(op, "get") == 0) {
        const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(req, "key"));
        if (!key) {
            cJSON_AddStringToObject(resp, "error", "missing_key");
        } else {
            char val[128] = {0};
            esp_err_t err = wifi_cfg_get_var(key, val, sizeof(val));
            if (err != ESP_OK) {
                cJSON_AddStringToObject(resp, "error", "not_found");
            } else {
                cJSON_AddStringToObject(resp, "key", key);
                cJSON_AddStringToObject(resp, "value", val);
            }
        }
    } else if (strcmp(op, "set") == 0) {
        const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(req, "key"));
        const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(req, "value"));
        if (!key || !value) {
            cJSON_AddStringToObject(resp, "error", "missing_key_or_value");
        } else {
            esp_err_t err = wifi_cfg_set_var(key, value);
            if (err == ESP_OK) {
                cJSON_AddBoolToObject(resp, "ok", true);
            } else {
                cJSON_AddStringToObject(resp, "error",
                    (err == ESP_ERR_NO_MEM) ? "store_full" : "rejected");
            }
        }
    } else if (strcmp(op, "del") == 0) {
        const char *key = cJSON_GetStringValue(cJSON_GetObjectItem(req, "key"));
        if (!key) {
            cJSON_AddStringToObject(resp, "error", "missing_key");
        } else {
            esp_err_t err = wifi_cfg_del_var(key);
            cJSON_AddBoolToObject(resp, "ok", err == ESP_OK);
            if (err != ESP_OK) {
                cJSON_AddStringToObject(resp, "error", "not_found");
            }
        }
    } else {
        cJSON_AddStringToObject(resp, "error", "unknown_op");
    }

    cJSON_Delete(req);
    return make_json_response(resp, outbuf, outlen);
}

static const char *prov_mode_str(wifi_provisioning_mode_t mode)
{
    switch (mode) {
        case WIFI_PROV_ON_FAILURE:         return "on_failure";
        case WIFI_PROV_WHEN_UNPROVISIONED: return "when_unprovisioned";
        case WIFI_PROV_MANUAL:             return "manual";
        default:                           return "unknown";
    }
}

static esp_err_t network_policy_endpoint(uint32_t session_id, const uint8_t *inbuf, ssize_t inlen,
                                          uint8_t **outbuf, ssize_t *outlen, void *priv)
{
    (void)session_id; (void)inbuf; (void)inlen; (void)priv;

    cJSON *root = cJSON_CreateObject();
    if (g_wifi_cfg) {
        cJSON_AddStringToObject(root, "provisioning_mode",
                                prov_mode_str(g_wifi_cfg->config.provisioning_mode));
        cJSON_AddNumberToObject(root, "max_retry_per_network",
                                g_wifi_cfg->config.max_retry_per_network);
        cJSON_AddNumberToObject(root, "retry_interval_ms",
                                g_wifi_cfg->config.retry_interval_ms);
        cJSON_AddNumberToObject(root, "retry_max_interval_ms",
                                g_wifi_cfg->config.retry_max_interval_ms);
        cJSON_AddBoolToObject(root, "auto_reconnect",
                              g_wifi_cfg->config.auto_reconnect);
        cJSON_AddNumberToObject(root, "max_reconnect_attempts",
                                g_wifi_cfg->config.max_reconnect_attempts);
        cJSON_AddNumberToObject(root, "saved_networks", g_wifi_cfg->network_count);
    }
    return make_json_response(root, outbuf, outlen);
}

// =============================================================================
// BLE disconnect workaround (IDF 5.5.3 NimBLE reconnect bug)
// =============================================================================
//
// On IDF 5.5.3 NimBLE, only the first BLE client to connect after boot can
// complete a provisioning session. Subsequent reconnects accept at LL,
// optionally exchange MTU, then hit supervision timeout — and the broken
// state only clears on full reboot. The bug reproduces deterministically
// across sec0 and sec1 with both the Espressif iOS app and esp_prov.
//
// Workaround: tear down and re-init the provisioning manager whenever a BLE
// client disconnects before credentials have been received. The disconnect
// handler queues a restart (s_restart_pending), the existing WIFI_PROV_EVT_END
// path runs MGR_DEINIT(), then we re-enter wifi_cfg_prov_start(). Edge cases
// (creds-already-received, explicit stop, already-pending) are short-circuited
// by guards below.

// Move the candidate received at CRED_RECV into the durable network store
// (upsert on duplicate SSID) and clear it. No-op when nothing is pending.
static void persist_pending_network(void)
{
    if (!s_pending_network_valid) {
        return;
    }
    esp_err_t err = wifi_cfg_upsert_network(&s_pending_network);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to persist provisioned network %s: %s",
                 s_pending_network.ssid, esp_err_to_name(err));
    }
    memset(&s_pending_network, 0, sizeof(s_pending_network));
    s_pending_network_valid = false;
}

// True when the reboot-on-success behavior is active (default-on
// unless the app explicitly opted out via the config flag).
static bool reboot_on_success_enabled(void)
{
    return g_wifi_cfg && !g_wifi_cfg->config.prov_ble.disable_reboot_on_provisioning_success;
}

// Runs on the esp_timer task, which must not block, so it doesn't restart
// here: esp_restart() runs the shutdown handlers (esp_wifi_stop() and the
// like). Hand off to the default event loop -- the task
// on_protocomm_ble_disconnect() already restarts from -- the way
// wifi_prov_mgr defers its own cleanup timer.
static void reboot_timer_callback(void *arg)
{
    (void)arg;
    if (esp_event_post(WIFI_CFG_PROV_REBOOT_EVENT, 0, NULL, 0, 0) != ESP_OK) {
        // Event queue full: try again shortly rather than wait here.
        esp_timer_start_once(s_reboot_timer, 100 * 1000);
    }
}

static void reboot_event_handler(void *arg, esp_event_base_t base,
                                 int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    ESP_LOGW(TAG, "Reboot backstop fired (BLE client never disconnected); restarting");
    esp_restart();
}

static void on_protocomm_ble_disconnect(void *arg, esp_event_base_t base,
                                        int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;

    if (!s_prov_active) {
        ESP_LOGD(TAG, "BLE disconnect: ignored (prov mgr not active)");
        return;
    }

    // Reboot-on-success path: if credentials were delivered before the
    // client disconnected, the provisioning flow is over and the
    // cleanest recovery is a reboot. esp_restart() doesn't return, so
    // we don't bother coordinating with the backstop timer.
    if (s_creds_received && reboot_on_success_enabled()) {
        ESP_LOGI(TAG, "Provisioning complete; client disconnected, rebooting");
        // The client may drop before the manager reports CRED_SUCCESS. The
        // candidate held since CRED_RECV would be lost across the reboot,
        // leaving the device unprovisioned, so persist it unverified here —
        // the pre-deferral behaviour for exactly this window.
        if (s_pending_network_valid) {
            ESP_LOGW(TAG, "Connection not yet confirmed; saving %s unverified",
                     s_pending_network.ssid);
            persist_pending_network();
        }
        // Brief delay so the final log line drains and any in-flight
        // protocomm response finishes flushing before the reboot.
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
    }

    if (g_wifi_cfg && g_wifi_cfg->config.prov_ble.disable_disconnect_restart) {
        ESP_LOGD(TAG, "BLE disconnect: ignored (workaround disabled by config)");
        return;
    }
    if (s_explicit_stop) {
        ESP_LOGD(TAG, "BLE disconnect: ignored (explicit stop in progress)");
        return;
    }
    if (s_creds_received) {
        ESP_LOGD(TAG, "BLE disconnect: ignored (credentials already received)");
        return;
    }
    if (s_restart_pending) {
        ESP_LOGD(TAG, "BLE disconnect: ignored (restart already pending)");
        return;
    }

    s_restart_count++;
    ESP_LOGW(TAG, "BLE client disconnected mid-flow (restart #%lu); restarting "
                  "prov mgr (workaround for IDF NimBLE reconnect bug)",
             (unsigned long)s_restart_count);
    s_restart_pending = true;
    // Async: WIFI_PROV_EVT_END fires after cleanup_delay_ms; the restart
    // happens from prov_event_handler when END arrives.
    WIFI_PROV_MGR_STOP();
}

// Restore balanced Wi-Fi/BT coexistence arbitration if provisioning biased it
// toward BT (see wifi_cfg_prov_start). No-op when the bias was never applied
// or has already been restored.
static void restore_coex(void)
{
    if (s_coex_pref_set) {
        esp_coex_preference_set(ESP_COEX_PREFER_BALANCE);
        s_coex_pref_set = false;
    }
}

// ESP32-C5 all-band scans do not complete while Bluetooth is active
// (Espressif IDFGH-15407). The provisioning manager owns its prov-scan
// handler, so the library cannot bracket that scan directly. Limit the radio
// to 2.4 GHz while the BLE provisioning service is running, then restore the
// application's original band mode on every stop/error path.
static esp_err_t limit_c5_prov_scan_band(void)
{
#if WIFI_CFG_C5_BLE_SCAN_WORKAROUND
    if (s_c5_band_mode_limited) return ESP_OK;

    wifi_band_mode_t band_mode;
    esp_err_t err = esp_wifi_get_band_mode(&band_mode);
    if (err != ESP_OK) return err;
    if (band_mode == WIFI_BAND_MODE_2G_ONLY) return ESP_OK;

    err = esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY);
    if (err != ESP_OK) return err;

    s_c5_saved_band_mode = band_mode;
    s_c5_band_mode_limited = true;
    ESP_LOGW(TAG, "C5 BLE provisioning scans limited to 2.4 GHz (IDFGH-15407 workaround)");
#endif
    return ESP_OK;
}

static void restore_c5_prov_scan_band(void)
{
#if WIFI_CFG_C5_BLE_SCAN_WORKAROUND
    if (!s_c5_band_mode_limited) return;

    esp_err_t err = esp_wifi_set_band_mode(s_c5_saved_band_mode);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "restored C5 Wi-Fi band mode after BLE provisioning");
    } else {
        ESP_LOGE(TAG, "failed to restore C5 Wi-Fi band mode: %s", esp_err_to_name(err));
    }
    s_c5_band_mode_limited = false;
#endif
}

// =============================================================================
// Provisioning event handler
// =============================================================================

static void queue_pending_restart(void)
{
    if (s_restart_pending) {
        s_restart_pending = false;
        s_creds_received = false;
        ESP_LOGD(TAG, "Queueing prov mgr restart after BLE disconnect");
        wifi_cfg_send_event(WM_INT_EVT_PROV_BLE_RESTART);
    }
}

static void prov_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base != WIFI_PROV_EVENT_BASE) return;

    const wifi_cfg_prov_config_t *prov_cfg = g_wifi_cfg ? &g_wifi_cfg->config.prov_ble : NULL;

    switch (id) {
        case WIFI_PROV_EVT_INIT:
            ESP_LOGD(TAG, "Provisioning initialised");
            break;

        case WIFI_PROV_EVT_START:
            ESP_LOGI(TAG, "Provisioning started");
            s_prov_active = true;
            s_failed_attempts = 0;
            memset(&s_pending_network, 0, sizeof(s_pending_network));
            s_pending_network_valid = false;
            break;

        case WIFI_PROV_EVT_CRED_RECV: {
            wifi_sta_config_t *cfg = (wifi_sta_config_t *)data;
            if (!cfg) break;

            // Mark creds received so the BLE disconnect workaround doesn't
            // restart the manager when the client drops after sending them.
            s_creds_received = true;

            wifi_cfg_prov_creds_t creds = {0};
            // wifi_sta_config_t.ssid is fixed-size and may not be NUL-terminated.
            memcpy(creds.ssid, cfg->ssid,
                   sizeof(cfg->ssid) > sizeof(creds.ssid) - 1
                       ? sizeof(creds.ssid) - 1 : sizeof(cfg->ssid));
            memcpy(creds.password, cfg->password,
                   sizeof(cfg->password) > sizeof(creds.password) - 1
                       ? sizeof(creds.password) - 1 : sizeof(cfg->password));
            ESP_LOGI(TAG, "Credentials received for %s", creds.ssid);

            // Hold the candidate until CRED_SUCCESS. CRED_RECV only means the
            // protocol accepted its shape; the SSID may be absent or its
            // password wrong, and neither belongs in the durable reconnect
            // list. A later attempt replaces this candidate.
            memset(&s_pending_network, 0, sizeof(s_pending_network));
            strncpy(s_pending_network.ssid, creds.ssid,
                    sizeof(s_pending_network.ssid) - 1);
            strncpy(s_pending_network.password, creds.password,
                    sizeof(s_pending_network.password) - 1);
            s_pending_network.priority = 10;
            s_pending_network_valid = true;

            wifi_cfg_event_post(WIFI_CFG_EVENT_PROV_CRED_RECV, &creds, sizeof(creds));
            if (prov_cfg && prov_cfg->on_credentials_received) {
                prov_cfg->on_credentials_received(&creds, prov_cfg->event_ctx);
            }
            break;
        }

        case WIFI_PROV_EVT_CRED_FAIL: {
            WIFI_PROV_FAIL_REASON_T *reason = (WIFI_PROV_FAIL_REASON_T *)data;
            int reason_val = reason ? (int)*reason : -1;
            ESP_LOGW(TAG, "Provisioning failed, reason=%d", reason_val);
            memset(&s_pending_network, 0, sizeof(s_pending_network));
            s_pending_network_valid = false;
            if (reason && *reason == WIFI_PROV_STA_AUTH_ERROR) {
                ESP_LOGW(TAG, "Bad password — accepting another attempt");
            }
            s_failed_attempts++;
            if (prov_cfg && prov_cfg->reset_on_failure) {
                int limit = prov_cfg->max_failed_attempts ? prov_cfg->max_failed_attempts : 3;
                if (s_failed_attempts >= limit) {
                    ESP_LOGW(TAG, "Too many failed attempts, resetting state machine");
                    WIFI_PROV_MGR_RESET_SM();
                    s_failed_attempts = 0;
                }
            }
            wifi_cfg_event_post(WIFI_CFG_EVENT_PROV_CRED_FAIL, &reason_val, sizeof(reason_val));
            if (prov_cfg && prov_cfg->on_credentials_failed) {
                prov_cfg->on_credentials_failed(reason_val, prov_cfg->event_ctx);
            }
            break;
        }

        case WIFI_PROV_EVT_CRED_SUCCESS:
            ESP_LOGI(TAG, "Provisioning credentials accepted");
            s_failed_attempts = 0;
            persist_pending_network();
            wifi_cfg_event_post(WIFI_CFG_EVENT_PROV_CRED_SUCCESS, NULL, 0);
            if (prov_cfg && prov_cfg->on_credentials_success) {
                prov_cfg->on_credentials_success(prov_cfg->event_ctx);
            }
            if (reboot_on_success_enabled()) {
                // Backstop reboot: fires if the BLE client never
                // disconnects on its own. The disconnect handler
                // reboots first when the client behaves; this just
                // guarantees we don't get stuck if it doesn't.
                // Default 15 s, not 3 s: the backstop must outlast the
                // client's status-poll interval (ESPProvision polls every
                // ~5 s) plus associate+DHCP, or the device can reboot in
                // the gap between two polls — after it connected but before
                // the client saw "connected" — causing a false failure on
                // the client. Reproduced on Security 2 (slow SRP handshake).
                uint32_t wait = (prov_cfg && prov_cfg->reboot_max_wait_ms)
                                ? prov_cfg->reboot_max_wait_ms : 15000;
                if (s_reboot_timer) {
                    esp_timer_stop(s_reboot_timer);  // start_once fails while armed
                    esp_timer_start_once(s_reboot_timer, (uint64_t)wait * 1000);
                    ESP_LOGI(TAG, "Reboot scheduled in %lu ms (or sooner on client disconnect)",
                             (unsigned long)wait);
                }
            } else if (prov_cfg && prov_cfg->stop_after_success) {
                WIFI_PROV_MGR_STOP();
            }
            break;

        case WIFI_PROV_EVT_END:
            ESP_LOGI(TAG, "Provisioning finished");
            s_prov_active = false;
            memset(&s_pending_network, 0, sizeof(s_pending_network));
            s_pending_network_valid = false;
            // Auto-stop is always disabled — END only fires after the
            // library-level lifecycle calls wifi_cfg_prov_stop(). Deinit
            // here finalises the protocomm teardown.
#ifndef ARDUINO_ARCH_ESP32
            if (s_prov_initialized) {
                WIFI_PROV_MGR_DEINIT();
                s_prov_initialized = false;
            }
#endif
            // Coex bias was raised in favour of BT during provisioning so
            // BLE GATT survives concurrent Wi-Fi scans (see wifi_cfg_prov_start).
            // The BLE link is no longer load-bearing here — restore balanced
            // arbitration so post-provisioning Wi-Fi throughput isn't penalised.
            restore_coex();
            restore_c5_prov_scan_band();
            // BLE disconnect workaround: if the manager was torn down because
            // a client dropped mid-flow, re-arm it now that protocomm is
            // fully shut down. Defer to wifi_cfg_task so the heavy MGR_INIT
            // (which pulls in NimBLE host init) runs with that task's stack
            // rather than the sys_evt task's — calling wifi_cfg_prov_start()
            // directly here overflows sys_evt's stack.
#ifndef ARDUINO_ARCH_ESP32
            queue_pending_restart();
#endif
            break;

        case WIFI_PROV_EVT_DEINIT:
            ESP_LOGD(TAG, "Provisioning deinitialised");
            s_prov_active = false;
            s_prov_initialized = false;
#ifdef ARDUINO_ARCH_ESP32
            // Wait for Arduino's final event before a restart, otherwise a
            // stale DEINIT could clear the new session's initialized state.
            if (s_prov_stopped) xSemaphoreGive(s_prov_stopped);
            queue_pending_restart();
#endif
            break;

        default:
            break;
    }
}

// =============================================================================
// Public lifecycle
// =============================================================================

esp_err_t wifi_cfg_prov_init(void)
{
    if (s_prov_initialized) {
        return ESP_OK;
    }

#ifdef ARDUINO_ARCH_ESP32
    if (!s_prov_stopped) {
        s_prov_stopped = xSemaphoreCreateBinary();
        if (!s_prov_stopped) return ESP_ERR_NO_MEM;
    }
#endif

    esp_err_t err = esp_event_handler_register(WIFI_PROV_EVENT_BASE,
                                               ESP_EVENT_ANY_ID,
                                               &prov_event_handler, NULL);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "register prov event handler: %s", esp_err_to_name(err));
    }

    // Reboot-on-success backstop timer (one-shot, period set on start).
    if (!s_reboot_timer) {
        const esp_timer_create_args_t reboot_timer_args = {
            .callback = reboot_timer_callback,
            .name = "prov_reboot",
        };
        if (esp_event_handler_register(WIFI_CFG_PROV_REBOOT_EVENT, ESP_EVENT_ANY_ID,
                                       &reboot_event_handler, NULL) != ESP_OK ||
            esp_timer_create(&reboot_timer_args, &s_reboot_timer) != ESP_OK) {
            ESP_LOGW(TAG, "Failed to create reboot backstop timer");
        }
    }

    return ESP_OK;
}

esp_err_t wifi_cfg_prov_deinit(void)
{
#ifndef ARDUINO_ARCH_ESP32
    // END normally deinitializes the manager on the event-loop task. Remove
    // that handler first so it cannot race this caller's synchronous deinit.
    // Unregister also waits for a handler already executing to finish.
    esp_event_handler_unregister(WIFI_PROV_EVENT_BASE,
                                 ESP_EVENT_ANY_ID,
                                 &prov_event_handler);
#endif
    if (s_disconnect_handler_registered) {
        esp_event_handler_unregister(WIFI_CFG_PROV_TRANSPORT_EVENT,
                                     PROTOCOMM_TRANSPORT_BLE_DISCONNECTED,
                                     &on_protocomm_ble_disconnect);
        s_disconnect_handler_registered = false;
    }

    // Full library teardown — the app is shutting us down, so the reboot
    // backstop must not fire, and the BLE disconnect workaround must not
    // queue a restart from any in-flight disconnect event (wifi_cfg_prov_stop()
    // below sets s_explicit_stop and clears s_restart_pending for that).
    if (s_reboot_timer) {
        esp_timer_stop(s_reboot_timer);
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
        esp_event_handler_unregister(WIFI_CFG_PROV_REBOOT_EVENT, ESP_EVENT_ANY_ID,
                                     &reboot_event_handler);
    }

    wifi_cfg_prov_stop();

#ifdef ARDUINO_ARCH_ESP32
    // WiFiGeneric deinitializes the manager on END, even when WiFiProv is
    // never used by the sketch. Calling MGR_DEINIT here concurrently can
    // destroy the SDK mutex while its stop_service() is still waiting on it.
    if (s_prov_initialized) xSemaphoreTake(s_prov_stopped, portMAX_DELAY);
    esp_event_handler_unregister(WIFI_PROV_EVENT_BASE,
                                 ESP_EVENT_ANY_ID,
                                 &prov_event_handler);
    if (s_prov_stopped) {
        vSemaphoreDelete(s_prov_stopped);
        s_prov_stopped = NULL;
    }
#else
    if (s_prov_initialized) {
        WIFI_PROV_MGR_DEINIT();
        s_prov_initialized = false;
    }
#endif
    // Force-teardown path: WIFI_PROV_EVT_END may not get a chance to run, so
    // restore radio policy here too. No-op if already restored by the event
    // handler.
    restore_coex();
    restore_c5_prov_scan_band();
    // Reset workaround state so a later init+start session begins clean.
    s_creds_received  = false;
    s_explicit_stop   = false;
    s_restart_count   = 0;
    return ESP_OK;
}

esp_err_t wifi_cfg_prov_start(void)
{
    if (s_prov_active) {
        return ESP_OK;
    }
    if (!g_wifi_cfg) {
        return ESP_ERR_INVALID_STATE;
    }

    // Fresh start: clear the workaround flags carried over from a prior
    // session. s_restart_pending is cleared by the END handler that
    // re-entered us; this just defends against stale state.
    s_explicit_stop  = false;
    s_creds_received = false;

    const wifi_cfg_prov_config_t *prov = &g_wifi_cfg->config.prov_ble;

    // Scheme-level customisations must be applied before wifi_prov_mgr_init,
    // since scheme_ble caches them at init time.
#if WIFI_CFG_ARDUINO_NIMBLE
    // Clear optional advertising settings when a later begin() uses defaults.
    WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID((uint8_t *)prov->service_uuid128);
    WIFI_PROV_SCHEME_BLE_SET_MFG_DATA((uint8_t *)prov->manufacturer_data,
                                     prov->manufacturer_data ? (ssize_t)prov->manufacturer_data_len : 0);
#else
    if (prov->service_uuid128) {
        // The IDF prototype is non-const; the bytes are only read but we
        // cast through to satisfy the signature.
        WIFI_PROV_SCHEME_BLE_SET_SERVICE_UUID((uint8_t *)prov->service_uuid128);
    }
    if (prov->manufacturer_data && prov->manufacturer_data_len > 0) {
        WIFI_PROV_SCHEME_BLE_SET_MFG_DATA((uint8_t *)prov->manufacturer_data,
                                          (ssize_t)prov->manufacturer_data_len);
    }
#endif
#ifndef WIFI_CFG_USE_NETWORK_PROV
    if (prov->random_addr) {
        WIFI_PROV_SCHEME_BLE_SET_RANDOM_ADDR(prov->random_addr);
    }
#endif

    WIFI_PROV_MGR_CONFIG_T cfg = {
        .scheme = WIFI_PROV_SCHEME_BLE,
        .scheme_event_handler = resolve_scheme_event_handler(),
#if !defined(WIFI_CFG_USE_NETWORK_PROV) && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
        // wifi_prov_mgr_config_t.wifi_prov_conn_cfg was added in ESP-IDF 5.5;
        // on 5.4 the manager has no per-session connect-attempt control, so the
        // wifi_conn_attempts knob is simply not applied there.
        .wifi_prov_conn_cfg = {
            .wifi_conn_attempts = prov->wifi_conn_attempts,
        },
#endif
    };

#ifdef ARDUINO_ARCH_ESP32
    // A previous disconnect/restart may have left a completion token.
    if (s_prov_stopped) xSemaphoreTake(s_prov_stopped, 0);
#endif
    esp_err_t err = WIFI_PROV_MGR_INIT(cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi_prov_mgr_init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_prov_initialized = true;

    // Always disable auto-stop. The library's higher-level lifecycle
    // (stop_provisioning_on_connect + provisioning_teardown_delay_ms)
    // drives the stop, and cleanup_delay_ms becomes the protocomm grace.
    uint32_t cleanup = prov->cleanup_delay_ms ? prov->cleanup_delay_ms : 1000;
    if (cleanup < 100) cleanup = 100;
    WIFI_PROV_MGR_DISABLE_AUTO_STOP(cleanup);

#ifndef WIFI_CFG_USE_NETWORK_PROV
    if (prov->keep_ble_on_after_stop) {
        WIFI_PROV_MGR_KEEP_BLE_ON(1);
    }
#endif

    // App-info metadata exposed on the standard proto-ver endpoint.
    // wifi_prov_mgr_set_app_info() takes `const char **` (non-const inner
    // pointer); the cast is safe because the manager only reads the array.
    for (size_t i = 0; i < prov->app_info_count; i++) {
        const wifi_cfg_prov_app_info_t *info = &prov->app_infos[i];
        if (!info->label) continue;
        WIFI_PROV_MGR_SET_APP_INFO(info->label, info->version,
                                   (const char **)info->capabilities,
                                   info->capability_count);
    }

    // Built-in endpoints — create BEFORE start so the manager includes
    // them in the initial protocol set.
    //
    // Creating is what allocates the GATT characteristic; registering only
    // attaches a handler to a name. The two fail independently, and only the
    // create is in a position to notice a name the transport will have no way
    // to reach — which is why PROV_ENDPOINT_NETWORK_INFO was registered here
    // for several releases while never being created, leaving its handler
    // unreachable and absent from every GATT dump. Both results are checked
    // now so the next one says so at boot instead of from a bus trace.
    endpoint_create_checked(PROV_ENDPOINT_VERSION);
    endpoint_create_checked(PROV_ENDPOINT_CAPABILITIES);
    endpoint_create_checked(PROV_ENDPOINT_VARS);
    endpoint_create_checked(PROV_ENDPOINT_NETWORK_POLICY);
    endpoint_create_checked(PROV_ENDPOINT_NETWORK_INFO);

    // User-supplied custom endpoints
    for (size_t i = 0; i < prov->custom_endpoint_count; i++) {
        if (!prov->custom_endpoints[i].name) continue;
        endpoint_create_checked(prov->custom_endpoints[i].name);
    }

    WIFI_PROV_SECURITY_T sec = resolve_security();
    const void *sec_params = NULL;
    const char *sec1_pop = NULL;
    static WIFI_PROV_SECURITY2_PARAMS_T sec2_params;

    if (sec == WIFI_PROV_SECURITY_2) {
        // Validation in wifi_cfg_prov_validate() guarantees these pointers
        // are non-NULL when Security 2 is selected. protocomm declares
        // salt/verifier as `const char *` even though they're opaque
        // bytes — the cast is purely cosmetic.
        sec2_params.salt         = (const char *)prov->security2_salt;
        sec2_params.salt_len     = (uint16_t)prov->security2_salt_len;
        sec2_params.verifier     = (const char *)prov->security2_verifier;
        sec2_params.verifier_len = (uint16_t)prov->security2_verifier_len;
        sec_params = (const void *)&sec2_params;
    } else if (sec == WIFI_PROV_SECURITY_1) {
        sec1_pop = resolve_pop();
        sec_params = (const void *)sec1_pop;
    }

    char device_name[32];
    wifi_cfg_expand_template(resolve_device_name_template(),
                             device_name, sizeof(device_name));

    err = limit_c5_prov_scan_band();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to select C5 provisioning scan band: %s",
                 esp_err_to_name(err));
        WIFI_PROV_MGR_DEINIT();
        s_prov_initialized = false;
        return err;
    }

    // Bias Wi-Fi/BT coexistence toward BT for the duration of provisioning.
    // The iOS "ESP BLE Provisioning" app drives a full-channel active Wi-Fi
    // scan over the prov-scan endpoint; with balanced coex on the single
    // 2.4 GHz transceiver the scan starves BLE LL packets long enough to
    // trip the link supervision timeout (HCI 0x08), and the iOS app appears
    // to hang on the "Scanning for WiFi" screen. PREFER_BT keeps the GATT
    // link alive through the scan window. Restored to BALANCE in
    // WIFI_PROV_EVT_END once protocomm has fully torn down.
    {
        esp_err_t coex_err = esp_coex_preference_set(ESP_COEX_PREFER_BT);
        if (coex_err == ESP_OK) {
            s_coex_pref_set = true;
            ESP_LOGD(TAG, "coex preference set to PREFER_BT");
        } else {
            ESP_LOGW(TAG, "coex preference set returned %s (0x%x); BLE may starve during Wi-Fi scan",
                     esp_err_to_name(coex_err), coex_err);
        }
    }

    ESP_LOGI(TAG, "starting prov mgr: sec=%d device=%s", (int)sec, device_name);
    err = WIFI_PROV_MGR_START(sec, sec_params, device_name, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi_prov_mgr_start: %s", esp_err_to_name(err));
        WIFI_PROV_MGR_DEINIT();
        s_prov_initialized = false;
        restore_coex();
        restore_c5_prov_scan_band();
        return err;
    }

    // Register endpoint handlers AFTER start (per Espressif sample code).
    endpoint_register_checked(PROV_ENDPOINT_VERSION,        version_endpoint,        NULL);
    endpoint_register_checked(PROV_ENDPOINT_CAPABILITIES,   capabilities_endpoint,   NULL);
    endpoint_register_checked(PROV_ENDPOINT_VARS,           vars_endpoint,           NULL);
    endpoint_register_checked(PROV_ENDPOINT_NETWORK_POLICY, network_policy_endpoint, NULL);
    endpoint_register_checked(PROV_ENDPOINT_NETWORK_INFO,   network_info_endpoint,   NULL);

    for (size_t i = 0; i < prov->custom_endpoint_count; i++) {
        const wifi_cfg_prov_custom_endpoint_t *ep = &prov->custom_endpoints[i];
        if (!ep->name || !ep->handler) continue;
        endpoint_register_checked(ep->name, ep->handler, ep->user_ctx);
    }

    // Subscribe to BLE transport disconnects for the IDF NimBLE workaround.
    // Registered here (after MGR_START) so the protocomm BLE transport is
    // guaranteed up. Guarded by s_disconnect_handler_registered because
    // restart cycles call _start() repeatedly without _deinit() in between.
    if (!s_disconnect_handler_registered) {
        esp_err_t derr = esp_event_handler_register(WIFI_CFG_PROV_TRANSPORT_EVENT,
                                                    PROTOCOMM_TRANSPORT_BLE_DISCONNECTED,
                                                    &on_protocomm_ble_disconnect,
                                                    NULL);
        if (derr == ESP_OK) {
            s_disconnect_handler_registered = true;
        } else {
            ESP_LOGW(TAG, "register protocomm BLE disconnect handler: %s — "
                          "NimBLE reconnect workaround disabled this session",
                     esp_err_to_name(derr));
        }
    }

    s_prov_active = true;
    ESP_LOGI(TAG, "Provisioning advertising as %s", device_name);
    return ESP_OK;
}

esp_err_t wifi_cfg_prov_stop(void)
{
    if (!s_prov_active && !s_prov_initialized) {
        return ESP_OK;
    }
    // Signal the BLE disconnect handler not to queue a restart: this stop
    // was app-driven, not a bug recovery. Must be set before MGR_STOP()
    // because protocomm tears down the link synchronously and the
    // disconnect event may arrive before this function returns.
    s_explicit_stop = true;
    // Clear any restart that the disconnect handler already queued — the
    // app is taking over, so the workaround should yield.
    s_restart_pending = false;
    // wifi_prov_mgr_stop_provisioning() is asynchronous when auto-stop is
    // disabled: it schedules teardown after cleanup_delay_ms and fires
    // WIFI_PROV_EVT_END once protocomm is fully torn down. The event
    // handler calls wifi_prov_mgr_deinit() at that point.
    WIFI_PROV_MGR_STOP();
    s_prov_active = false;
    return ESP_OK;
}

#else // !(CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING && CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE)

#include "esp_wifi_config_priv.h"

esp_err_t wifi_cfg_prov_init(void)   { return ESP_OK; }
esp_err_t wifi_cfg_prov_deinit(void) { return ESP_OK; }
esp_err_t wifi_cfg_prov_start(void)  { return ESP_OK; }
esp_err_t wifi_cfg_prov_stop(void)   { return ESP_OK; }
esp_err_t wifi_cfg_prov_validate(const wifi_cfg_prov_config_t *prov) { (void)prov; return ESP_OK; }

#endif
