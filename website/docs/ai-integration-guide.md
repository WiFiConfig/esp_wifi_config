---
sidebar_position: 2
title: AI Integration Guide
description: For AI coding assistants — structured questionnaire and code generation recipes for integrating ESP WiFi Config
---

# AI Integration Guide

This page is written for AI coding assistants (Claude Code, Codex, Cursor, etc.) to help them integrate ESP WiFi Config into a user's ESP-IDF project. It is structured as a decision tree: walk through the questions with the user, collect their answers, then generate the appropriate code using the recipes at the bottom.

If you are a human reading this, you can follow the same flow — answer the questions, then use the matching recipe.

A standalone version of this questionnaire is available at [/llms-onboarding.txt](/llms-onboarding.txt) for loading into an AI coding agent's context.

---

## Prerequisites (always required)

Every project using ESP WiFi Config needs:

1. **ESP-IDF >= 5.4** installed and configured
2. **NVS flash** initialized before calling `wifi_cfg_init()`

---

## Question Flow

Questions are numbered. Some are conditional — only ask them if the indicated condition is met. Early answers prune later questions.

### Q1: Target chip

> What ESP32 chip are you targeting?

| Target | WiFi | Bluetooth | Notes |
|---|---|---|---|
| ESP32 | Yes | Classic + BLE | Most common, 2.4GHz only |
| ESP32-S2 | Yes | **No** | No BLE — skip all BLE/Improv BLE options |
| ESP32-S3 | Yes | BLE | USB-OTG, 2.4GHz only |
| ESP32-C3 | Yes | BLE | RISC-V, low cost |
| ESP32-C5 | Yes | BLE | WiFi 6, 2.4 + 5 GHz. With BLE provisioning, use ESP-IDF 5.5+ so scans during BLE see 5 GHz |
| ESP32-C6 | Yes | BLE | WiFi 6, Thread/Zigbee |
| ESP32-H2 | **No** | BLE | **No WiFi — this library cannot be used** |

**Gate:** If ESP32-H2, stop. If ESP32-S2, disable all BLE and Improv BLE options in subsequent questions.

### Q2: Installation method

> How do you want to install the library?

| Method | Action |
|---|---|
| **ESP-IDF Component Manager** (recommended) | Add `thorrak/esp_wifi_config: "*"` to `main/idf_component.yml` |
| **Manual** | Clone into `components/` (no third-party dependencies) |
| **PlatformIO** | Add to `lib_deps` in `platformio.ini` |

This affects project setup but not runtime code.

### Q3: Provisioning interfaces

> Which provisioning interfaces do you want to enable? (select all that apply)

| Interface | Description | Requires | Kconfig |
|---|---|---|---|
| **SoftAP + Captive Portal** | Device creates a WiFi AP; user connects and configures via browser popup | Nothing extra | (none — runtime `enable_ap = true`) |
| **Web UI** | Embedded Preact frontend served on the captive portal (richer than plain API) | SoftAP enabled | `CONFIG_WIFI_CFG_ENABLE_WEBUI=y` |
| **Network Provisioning (BLE)** | Provision via Espressif's official "ESP BLE Provisioning" app or `esp_prov` Python tool | Bluetooth-capable chip | `CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y` + BT stack |
| **Improv WiFi (BLE)** | Open standard provisioning via Chrome/Edge Web Bluetooth or ESPHome app | Bluetooth-capable chip | `CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y` + BT stack — **mutually exclusive** with Network Provisioning BLE |
| **Improv WiFi (Serial)** | Open standard provisioning via Chrome/Edge Web Serial | UART access, or the built-in USB port on ESP32-S3/C3/C5/C6 | `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y` |
| **CLI** | Serial console commands (`wifi status`, `wifi scan`, etc.) | ESP Console REPL init in app code | `CONFIG_WIFI_CFG_ENABLE_CLI=y` |
| **None** | No provisioning — device only connects to hardcoded/NVS networks | — | — |

**If "None" is selected:** Skip Q4–Q8, jump to Q9.

**Guidance for the user:** Most consumer IoT devices want **SoftAP + Captive Portal** at minimum. Adding **Network Provisioning BLE** (Espressif's standard apps) or **Improv BLE** (Web Bluetooth / ESPHome ecosystem) gives a smoother mobile experience — pick one, they cannot both ship in the same firmware. **Improv Serial** is useful for development/flashing workflows. **CLI** is primarily for development/debugging.

### Q4: When should provisioning activate?

> When should the provisioning interfaces start?

| Mode | `provisioning_mode` value | Best for |
|---|---|---|
| **When connection fails** | `WIFI_PROV_ON_FAILURE` (0, **the default**) | Most IoT devices — try saved networks first, fall back to provisioning |
| **First boot only** | `WIFI_PROV_WHEN_UNPROVISIONED` (1) | Configure once, never show provisioning again |
| **Manual trigger only** | `WIFI_PROV_MANUAL` (2) | App controls when provisioning starts (e.g., button press, GPIO) |

**Default recommendation:** `WIFI_PROV_ON_FAILURE`, which `WIFI_CFG_DEFAULTS` already supplies — omit the field entirely unless the user wants another mode.

:::caution `WIFI_PROV_ALWAYS` is deprecated
The value still exists in the enum, marked deprecated (to be removed in 0.6.0), but does nothing: `wifi_cfg_init()` replaces it with `WIFI_PROV_MANUAL` and logs a warning. `wifi_prov_mgr_start_provisioning()` calls `nimble_port_init()`, which fails if the app has already brought up the BLE stack. There is no always-on mode. The app can call `wifi_cfg_start_provisioning()` after `wifi_cfg_init()`, but the request runs only after the boot connection attempt, starting BLE network provisioning drops the station connection once, and it fails if the app owns the BLE stack. For an always-accessible config UI, prefer exposing the SoftAP captive portal or REST API after provisioning completes.
:::

### Q5: Per-interface configuration

Only ask about interfaces selected in Q3.

#### Q5a: SoftAP settings (if SoftAP selected)

> Do you want to customize the AP name, password, or IP?

| Setting | Default | Notes |
|---|---|---|
| AP SSID | `WIFI_CFG_DEFAULT_AP_SSID` = `"ESP32-Config"` | Supports `{id}` placeholder for last 3 MAC bytes (e.g., `"MyDevice-{id}"` → `"MyDevice-AABBCC"`) |
| AP Password | `WIFI_CFG_DEFAULT_AP_PASSWORD` = `""` (open network) | Set a password for a secured AP; must be 8+ characters if non-empty |
| AP IP | `WIFI_CFG_DEFAULT_AP_IP` = `"192.168.4.1"` | Only change if it conflicts with the user's network |

These three are public macros in `esp_wifi_config.h`. Naming `.default_ap`
in a designated initialiser replaces the whole sub-struct;
`wifi_cfg_init()` backfills the fields you leave blank.

#### Q5b: BLE settings (if Network Provisioning BLE or Improv BLE selected)

> Do you want to customize the BLE device name?

| Setting | Used by | Default | Notes |
|---|---|---|---|
| `.prov_ble.device_name` | Network Provisioning BLE | `"PROV_{id}"` | GAP name template; `{id}` replaced with last 3 MAC bytes (e.g. `"PROV_AB12CD"`) |
| `.prov_ble.security` | Network Provisioning BLE | `WIFI_CFG_PROV_SECURITY_1` | `_DEFAULT` resolves to Security 1. Set `_SECURITY_2` for SRP6a (also requires `security2_salt`/`_verifier`). |
| `.prov_ble.pop` | Network Provisioning BLE Security 1 | (none — NULL means no-PoP) | Set a per-device secret for production |
| `.prov_ble.reset_on_failure` / `.max_failed_attempts` | Network Provisioning BLE | `false` / `3` | Set `reset_on_failure = true` to accept fresh credentials after a wrong password without rebooting; the threshold already defaults to 3 |
| `.prov_ble.memory_policy` | Network Provisioning BLE | `WIFI_CFG_PROV_MEM_FREE_BTDM` | Bluetooth memory cleanup policy on prov deinit. Use `_FREE_BLE` if the app needs Classic BT after prov, `_FREE_BT` if it needs BLE, `_KEEP_ALL` if the app owns the BT stack. See [C API → Bluetooth memory policy](api/c-api). |
| `.improv.ble_device_name` | Improv BLE GAP advertising | `"ESP32-WiFi-{id}"` | `{id}` replaced with last 3 MAC bytes |
| `.improv.redirect_url` | Improv BLE and Serial | NULL (no URL sent) | Set `"http://{ip}"` only if the firmware serves HTTP on the station; first `{ip}` becomes the station IP. Must be a literal or static buffer |

> Which Bluetooth stack do you prefer?

| Stack | Kconfig | Flash / RAM | Notes |
|---|---|---|---|
| **NimBLE** | `CONFIG_BT_NIMBLE_ENABLED=y` | ~50 KB / ~20 KB | Recommended; supported by both Network Provisioning and Improv. |
| **Bluedroid** | `CONFIG_BT_BLUEDROID_ENABLED=y` | ~100 KB / ~40 KB | Also supported by both. Heavier but the long-standing ESP-IDF default. |

Improv BLE works with NimBLE and Bluedroid. Network Provisioning BLE
works with both as well (the manager itself selects the host based on
the active Kconfig).

#### Q5c: Improv settings (if Improv selected)

> What firmware name, version, and device name should Improv report?

| Setting | Required | Notes |
|---|---|---|
| `firmware_name` | Yes | Shown in Improv UI (e.g., project name) |
| `firmware_version` | Yes | Shown in Improv UI (e.g., `"1.0.0"`) |
| `device_name` | Yes | Human-readable device name |
| `on_identify` callback | No | Optional function to flash LED / beep when Improv sends Identify |

#### Q5d: Improv Serial settings (if Improv Serial selected)

> Which UART port and baud rate?

| Setting | Default | Notes |
|---|---|---|
| UART port | `0` | Usually UART0 for USB. On ESP32-S3/C3/C5/C6, Improv uses the built-in USB port instead while a computer is connected to it (`CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG`, default on) |
| Baud rate | `115200` | Match the monitor baud rate |

#### Q5e: CLI settings (if CLI selected)

No configuration needed from the user. The library auto-registers commands when `CONFIG_WIFI_CFG_ENABLE_CLI=y`. The user must initialize the ESP Console REPL in their `app_main()`.

### Q6: Shared HTTP server

> Does your application already run an HTTP server, or will it need one alongside the WiFi config endpoints?

| Scenario | Action |
|---|---|
| **No existing server, no custom endpoints needed** | Do nothing — the library creates and manages its own HTTPD |
| **No existing server, but I want to add custom endpoints** | After `wifi_cfg_init()`, call `wifi_cfg_get_httpd()` to get the server handle and register custom routes |
| **I already have an HTTP server** | Pass the existing `httpd_handle_t` via `.http.httpd` — the library registers its routes on your server |

**Why this matters:** If the user passes their own HTTPD, the library never creates or destroys the server — it only registers/unregisters its own URI handlers. This is important for apps that run a web server for purposes beyond WiFi config.

### Q7: Post-provisioning teardown

> After the device successfully connects to WiFi, what should happen to the provisioning interfaces?

#### Q7a: Tear down provisioning?

| Choice | Config |
|---|---|
| **Yes, stop AP/BLE after connecting** (most common) | `.stop_provisioning_on_connect = true` |
| **No, keep provisioning running** | `.stop_provisioning_on_connect = false` |

#### Q7b: Teardown delay (if tearing down)

> Should there be a delay before teardown so the captive portal UI can show the connection result?

| Choice | Config |
|---|---|
| **Yes, 5 seconds** (recommended) | `.provisioning_teardown_delay_ms = 5000` |
| **No delay** | `.provisioning_teardown_delay_ms = 0` |
| **Custom** | `.provisioning_teardown_delay_ms = <value>` |

#### Q7c: HTTP behavior after provisioning stops

> After provisioning stops, what should happen to the HTTP server?

| Choice | `http_post_prov_mode` | Use case |
|---|---|---|
| **Keep everything** (Web UI + API) | `WIFI_HTTP_FULL` | Device serves a local dashboard over STA |
| **Keep API only** | `WIFI_HTTP_API_ONLY` | Other devices on the network can query/manage WiFi config |
| **Shut down HTTP entirely** | `WIFI_HTTP_DISABLED` | Minimal resource usage after provisioning |

**Default recommendation:** `WIFI_HTTP_DISABLED` for resource-constrained headless devices, `WIFI_HTTP_API_ONLY` for devices that benefit from remote management, `WIFI_HTTP_FULL` if a web UI should remain accessible.

### Q8: Reconnection behavior

> If the device loses WiFi after a successful connection, what should happen?

#### Q8a: Auto-reconnect

| Choice | Config |
|---|---|
| **Yes, auto-reconnect** (recommended) | omit the field — `WIFI_CFG_DEFAULTS` sets it `true` |
| **No, just emit a disconnect event** | `.auto_reconnect = false` |

:::warning
`.auto_reconnect = false` only means false if the config **started from
`WIFI_CFG_DEFAULTS`**. `wifi_cfg_init()` does not patch unset fields, so a
struct built without the macro gets `false` whether the user asked for it or
not — and a zero `retry_interval_ms` on top of that makes init return
`ESP_ERR_INVALID_ARG`. Always emit `WIFI_CFG_DEFAULTS` as the first
initialiser.
:::

#### Q8b: Reconnect exhaustion (if auto-reconnect enabled)

> If reconnection fails repeatedly, what should happen?

| Choice | Config |
|---|---|
| **Retry forever** (default) | omit both fields — `max_reconnect_attempts` defaults to 0 |
| **After N failures, reboot** | `.max_reconnect_attempts = N` — `on_reconnect_exhausted` already defaults to `WIFI_ON_RECONNECT_EXHAUSTED_RESTART` |

:::caution `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` is deprecated
This option still exists in the enum, marked deprecated (to be removed in 0.6.0), but does nothing: `wifi_cfg_init()` replaces it with `max_reconnect_attempts = 0` — keep retrying indefinitely — and logs a warning. The re-enter-provisioning path would call `wifi_prov_mgr_start_provisioning()` → `nimble_port_init()`, which fails when the app already owns the BLE stack. Use `_RESTART` or indefinite retry.
:::

### Q9: Custom variables

> Does your application need key-value settings that are configurable through the provisioning interfaces? (e.g., server URL, device name, update interval)

If yes:
- Collect the variable names and default values
- These are set via `.default_vars` and `.default_var_count`
- Max variables controlled by `CONFIG_WIFI_CFG_MAX_VARS` (default 10)

### Q10: HTTP authentication

> Should the WiFi config REST API endpoints require authentication?

| Choice | Config |
|---|---|
| **No auth** (default) | Do nothing |
| **Basic Auth** | `.http.enable_auth = true`, `.http.auth_username = "..."`, `.http.auth_password = "..."` |

### Q11: Default networks

> Should the firmware include any hardcoded WiFi networks as fallbacks? (These are only written to NVS on first boot)

If yes:
- Collect SSIDs, passwords, and priorities (0–255, higher = tried first)
- Set via `.default_networks` and `.default_network_count`

---

## Code Generation

Once all questions are answered, generate three files:

### 1. sdkconfig.defaults

Build the sdkconfig from Q3 and Q5 answers:

```kconfig
# === Always required ===
# (none — defaults work for basic WiFi)

# === BLE host (if Q3 includes any BLE provisioning) ===
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y                  # or CONFIG_BT_BLUEDROID_ENABLED=y
CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=6144  # only if NimBLE
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y   # BLE adds ~100KB flash; ESP32-C5 needs more, see Gotchas

# === Network Provisioning BLE (if selected; mutually exclusive with Improv BLE) ===
# Security version, PoP, and device-name template are set on
# wifi_cfg_prov_config_t in your wifi_cfg_init() call — not in sdkconfig.
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y

# === Improv BLE (if selected; mutually exclusive with Network Provisioning) ===
# CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y

# === Improv Serial (independent of BLE — safe to combine with Network Provisioning) ===
# CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y
# CONFIG_ESP_CONSOLE_NONE=y   # optional with Improv Serial; without it the console shares Improv's port

# === Web UI (if Q3 includes Web UI) ===
CONFIG_WIFI_CFG_ENABLE_WEBUI=y

# === CLI (if Q3 includes CLI) ===
CONFIG_WIFI_CFG_ENABLE_CLI=y
```

### 2. main/idf_component.yml

```yaml
dependencies:
  thorrak/esp_wifi_config: "*"
```

### 3. main/main.c

Assemble the `wifi_cfg_config_t` struct from the collected answers. **`WIFI_CFG_DEFAULTS` must be the first initialiser** — it carries every documented default, and `wifi_cfg_init()` does not patch fields left at zero. The template below shows all fields — **only include fields where the user's answer differs from the default or where the field is required for their chosen interfaces**.

```c
#include "esp_wifi_config.h"
#include "nvs_flash.h"
#include "esp_log.h"

static const char *TAG = "app";

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    const esp_netif_ip_info_t *ip = (const esp_netif_ip_info_t *)data;
    ESP_LOGI(TAG, "Connected! IP: " IPSTR, IP2STR(&ip->ip));
    // >>> User's post-connection application logic goes here <<<
}

void app_main(void)
{
    // --- Required initialization ---
    nvs_flash_init();

    // --- Event subscriptions (before wifi_cfg_init) ---
    esp_event_handler_register(WIFI_CFG_EVENT, WIFI_CFG_EVENT_GOT_IP, on_got_ip, NULL);

    // --- WiFi Config initialization ---
    wifi_cfg_init(&(wifi_cfg_config_t){
        // REQUIRED first initialiser: every documented default.
        WIFI_CFG_DEFAULTS,

        // -- Default networks (Q11) --
        // .default_networks = (wifi_network_t[]){
        //     {"SSID", "password", PRIORITY},
        // },
        // .default_network_count = N,

        // -- Provisioning mode (Q4) --
        // Already WIFI_PROV_ON_FAILURE from the macro. Name it only for
        // another mode:
        // .provisioning_mode = WIFI_PROV_WHEN_UNPROVISIONED,  // Q4 answer

        // -- Provisioning teardown (Q7) --
        .stop_provisioning_on_connect = true,        // Q7a
        .provisioning_teardown_delay_ms = 5000,      // Q7b

        // -- HTTP post-provisioning (Q7c; macro sets WIFI_HTTP_FULL) --
        // .http_post_prov_mode = WIFI_HTTP_DISABLED, // Q7c answer

        // -- SoftAP (Q3 + Q5a) --
        .enable_ap = true,  // set to true if SoftAP selected in Q3
        // .default_ap = {
        //     .ssid = "MyDevice-{id}",   // Q5a; the rest is backfilled
        // },

        // -- Reconnection (Q8) --
        // auto_reconnect is true and max_reconnect_attempts is 0 from the
        // macro; on_reconnect_exhausted is already _RESTART (_PROVISION is
        // deprecated). Name these only to change them:
        // .auto_reconnect = false,            // Q8a
        // .max_reconnect_attempts = 10,       // Q8b (0 = infinite)

        // -- HTTP config (Q6, Q10). api_base_path and auth_username come
        //    from the macro. --
        // .http = {
        //     .httpd = my_server,             // Q6: pass existing server
        //     .enable_auth = true,            // Q10
        //     .auth_password = "changeme",    // Q10
        // },

        // -- Network Provisioning BLE (Q3 + Q5b)
        // Enabled via CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
        // NOTE: by default the device REBOOTS after a successful BLE
        // provisioning flow — there is no clean in-place teardown for
        // wifi_prov_mgr's BLE stack. Set
        // .disable_reboot_on_provisioning_success = true only if the
        // app owns the BLE/Wi-Fi handoff itself.
        // Defaults, so normally omitted: device_name ("PROV_{id}"),
        // security (Security 1), memory_policy (FREE_BTDM),
        // max_failed_attempts (3), reboot_max_wait_ms (15000 ms backstop),
        // disable_reboot_on_provisioning_success (false = reboot on).
        // .prov_ble = {
        //     .pop                 = "1234abcd",  // Security 1 PoP (NULL → no PoP)
        //     .wifi_conn_attempts  = 5,           // 0 = infinite
        //     .reset_on_failure    = true,        // accept retries without reboot
        //     .firmware_version    = "1.0.0",
        // },

        // -- Improv (Q3 + Q5b + Q5c + Q5d) --
        // Transports selected at compile time via Kconfig (CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE / _SERIAL).
        // .ble_device_name controls the BLE GAP advertised name (what BLE
        // scanners display). .device_name is what the Improv companion app
        // shows once it has connected.
        // .improv = {
        //     .ble_device_name = "ESP32-WiFi-{id}",  // Q5b
        //     .firmware_name = "my_project",         // Q5c
        //     .firmware_version = "1.0.0",           // Q5c
        //     .device_name = "My Device",            // Q5c
        //     .redirect_url = "http://{ip}",         // only if HTTP stays up on STA
        // },

        // -- Custom variables (Q9) --
        // .default_vars = (wifi_var_t[]){
        //     {"server_url", "https://api.example.com"},
        //     {"device_name", "my-device"},
        // },
        // .default_var_count = 2,
    });

    // --- CLI setup (if Q3 includes CLI) ---
    // esp_console_repl_t *repl = NULL;
    // esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    // repl_config.prompt = "esp> ";
    // esp_console_register_help_command();
    // esp_console_dev_usb_serial_jtag_config_t hw_config =
    //     ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    // esp_console_new_repl_usb_serial_jtag(&hw_config, &repl_config, &repl);
    // esp_console_start_repl(repl);

    // --- Shared HTTP server (if Q6 = "add custom endpoints") ---
    // httpd_handle_t server = wifi_cfg_get_httpd();
    // if (server) {
    //     httpd_uri_t my_endpoint = {
    //         .uri = "/api/my-data",
    //         .method = HTTP_GET,
    //         .handler = my_handler,
    //     };
    //     httpd_register_uri_handler(server, &my_endpoint);
    // }

    wifi_cfg_wait_connected(30000);
}
```

**Important code generation rules:**

1. **Only uncomment sections relevant to the user's answers.** Do not include commented-out blocks in the final output — only include active code.
2. **Subscribe to events before `wifi_cfg_init()`** to catch events fired during initialization.
3. **Use compound literals** for the config struct (the `&(wifi_cfg_config_t){...}` pattern) — this is idiomatic ESP-IDF C.
4. **Always emit `WIFI_CFG_DEFAULTS` as the first initialiser** in the struct. `wifi_cfg_init()` does not patch fields left at zero: without the macro, `retry_interval_ms` is 0 and init returns `ESP_ERR_INVALID_ARG`, and `auto_reconnect` silently comes out `false`. If the user needs no overrides at all, `wifi_cfg_init(NULL)` is equivalent and simpler.
5. **Do not set fields to their default values.** `provisioning_mode` and `on_reconnect_exhausted` default to `WIFI_PROV_ON_FAILURE` and `WIFI_ON_RECONNECT_EXHAUSTED_RESTART` via the macro, so omit them unless the user chose something else. (`WIFI_PROV_ALWAYS` and `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` are deprecated and do nothing; naming either draws a compiler warning, and `wifi_cfg_init()` logs one.)
6. **Include `#include "esp_console.h"`** only if CLI is enabled.

---

## Gotchas

1. **Must init NVS first**: Call `nvs_flash_init()` before `wifi_cfg_init()`. For robustness, handle `ESP_ERR_NVS_NO_FREE_PAGES` by erasing and re-initializing.
2. **Events go to the default event loop** under the `WIFI_CFG_EVENT` base. Handlers run on the event loop task, not on the emitting task.
3. **BLE requires Bluetooth enabled**: `CONFIG_BT_ENABLED=y` and either `CONFIG_BT_BLUEDROID_ENABLED=y` or `CONFIG_BT_NIMBLE_ENABLED=y`.
4. **BLE needs larger partition table**: Use `CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y` when enabling BLE. On the ESP32-C5, BLE provisioning outgrows its 1.5 MB too; use a custom `partitions.csv` with a bigger `factory` app (the `with_ble` example uses 1984 KB). On the classic ESP32, NimBLE plus Wi-Fi can run out of IRAM; `CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y` frees about 11 KB. The BLE host's GATT client, central role and (for Improv) pairing support are never used and can be turned off to save flash; see [Reducing Footprint](./guides/reducing-footprint).
5. **NimBLE needs stack size**: Set `CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=6144` when using NimBLE.
6. **Improv BLE works with both NimBLE and Bluedroid.**
7. **Network Provisioning BLE and Improv BLE are mutually exclusive**: `CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING` and `CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE` cannot be enabled together — they each want to own the BLE GAP advertising and the host stack. Improv Serial is independent of BLE and remains safe alongside Network Provisioning.
8. **Default networks are seeds**: They're only written to NVS on first boot. After that, NVS is the source of truth.
9. **Only the ESP32-C5 has 5GHz WiFi**: every other target is 2.4GHz only and cannot connect to 5GHz networks. On the C5 with BLE provisioning and ESP-IDF < 5.5, scans made while BLE is running only list 2.4GHz networks (IDFGH-15407); build with ESP-IDF 5.5+ to scan both bands.
10. **Register handlers before init**: call `esp_event_loop_create_default()` then `esp_event_handler_register()` before `wifi_cfg_init()` to catch events fired during initialization. `wifi_cfg_init()` creates the loop too, so creating it first is harmless.
11. **ESP32-S2 has no Bluetooth**: BLE and Improv BLE cannot be used.
12. **ESP32-H2 has no WiFi**: This library cannot be used on ESP32-H2.

---

## Quick Reference: Config Field Defaults

All of these come from `WIFI_CFG_DEFAULTS`. Omit them unless the user's
answer differs:

| Field | Default | Notes |
|---|---|---|
| `auto_reconnect` | `true` | Plain bool. `false` means false — provided you started from the macro |
| `max_retry_per_network` | `3` | 0 is accepted but no connection is ever attempted (init warns) |
| `retry_interval_ms` | `5000` | **0 → `ESP_ERR_INVALID_ARG`** |
| `retry_max_interval_ms` | `60000` | Exponential backoff cap. **0 → `ESP_ERR_INVALID_ARG`** |
| `max_reconnect_attempts` | `0` | 0 = infinite |
| `on_reconnect_exhausted` | `WIFI_ON_RECONNECT_EXHAUSTED_RESTART` | `_PROVISION` is deprecated |
| `provisioning_mode` | `WIFI_PROV_ON_FAILURE` | `WIFI_PROV_ALWAYS` is deprecated |
| `provisioning_teardown_delay_ms` | `0` | Recommend 5000 for captive portal |
| `http_post_prov_mode` | `WIFI_HTTP_FULL` | |
| `default_ap.ssid` | `"ESP32-Config"` | `WIFI_CFG_DEFAULT_AP_SSID` |
| `default_ap.password` | `""` (open) | `WIFI_CFG_DEFAULT_AP_PASSWORD` |
| `default_ap.ip` / `.gateway` | `"192.168.4.1"` | `WIFI_CFG_DEFAULT_AP_IP` |
| `default_ap.netmask` | `"255.255.255.0"` | |
| `default_ap.max_connections` | `4` | |
| `default_ap.dhcp_start` / `.dhcp_end` | `"192.168.4.2"` / `"192.168.4.20"` | |
| `http.api_base_path` | `"/api/wifi"` | |
| `http.auth_username` | `"admin"` | Only relevant if `enable_auth = true` |
| `http.auth_password` | `"admin"` | Only relevant if `enable_auth = true` |
| `improv.serial_uart_num` | `0` | From `CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM`. Used while no computer is on the built-in USB port |
| `improv.serial_baud_rate` | `115200` | From `CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD` |
| `prov_ble.cleanup_delay_ms` | `1000` | |
| `prov_ble.reboot_max_wait_ms` | `15000` | |
| `prov_ble.max_failed_attempts` | `3` | |

---

## Scenario Quick-Picks

If the user describes their use case in general terms, map to these common configurations:

`ON_FAILURE` is the default, so those rows need no `provisioning_mode`
field at all. `WIFI_PROV_ALWAYS` is deprecated — never recommend it; for
an always-reachable config surface, keep `http_post_prov_mode =
WIFI_HTTP_FULL` instead.

| Use case | Q4 mode | Interfaces | Post-prov HTTP | Reconnect |
|---|---|---|---|---|
| **Consumer IoT device** | `ON_FAILURE` (default) | SoftAP + Web UI | `DISABLED` | Retry forever |
| **Development / prototyping** | `ON_FAILURE` (default) | SoftAP + Web UI + CLI | `FULL` | Retry forever |
| **Mobile-app-provisioned device** | `ON_FAILURE` (default) | BLE (+ optionally SoftAP) | `DISABLED` | Reboot after N |
| **ESPHome-style device** | `ON_FAILURE` (default) | Improv BLE + SoftAP | `DISABLED` | Reboot after N |
| **Local dashboard / gateway** | `ON_FAILURE` (default) | SoftAP + Web UI | `FULL` | Retry forever |
| **Factory-configured device** | `MANUAL` | SoftAP + BLE (on button press) | `API_ONLY` | Reboot after N |
| **Headless sensor** | `ON_FAILURE` (default) | SoftAP only | `DISABLED` | Reboot after N |
