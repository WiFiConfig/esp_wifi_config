---
sidebar_position: 0
title: Provisioning Overview
toc_max_heading_level: 4
description: The ways a user can give a device its Wi-Fi credentials — SoftAP captive portal, BLE, Improv WiFi — and the options that control when they run
---

# Provisioning Overview

Provisioning is how a device with no Wi-Fi credentials gets them: the user
hands over an SSID and password (and, if your application defines them, its
[custom variables](../guides/custom-variables.md)), and the device joins the
network.

ESP WiFi Config ships three provisioning methods. Compile in any compatible
combination: every method writes to the same multi-network store, and the
library decides when they run and when they shut down.

## Provisioning methods

| Method | What the user does | Client | Enable (ESP-IDF) |
|---|---|---|---|
| [SoftAP & captive portal](./softap-captive-portal.md) | Joins the device's own Wi-Fi network; the setup page opens by itself | Any web browser | `CONFIG_WIFI_CFG_ENABLE_SOFTAP` (on by default) and `.enable_ap = true` |
| [BLE provisioning](./ble-gatt.md) | Pairs with the device from a mobile app over Bluetooth | Espressif's "ESP BLE Provisioning" app, `esp_prov`, or your own app | `CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING` |
| [Improv WiFi over BLE](./improv-wifi.md) | Connects from a web page or app over Bluetooth | [improv-wifi.com](https://www.improv-wifi.com/) in Chrome/Edge, ESPHome app | `CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE` |
| [Improv WiFi over Serial](./improv-wifi.md) | Plugs the device into a computer over USB | [improv-wifi.com](https://www.improv-wifi.com/) in Chrome/Edge (Web Serial) | `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` |

Arduino sketches select the same methods with `WIFI_CFG_ARDUINO_*` build flags;
see the [Arduino guide](../arduino.md).

### SoftAP and captive portal

The device starts its own access point. When a phone or laptop joins it, the
operating system's captive-portal check opens a browser on the device's setup
page, where the user scans for networks and enters a password. Nothing needs
to be installed, and it works from any phone or laptop; the trade-off is that
the user has to switch Wi-Fi networks for a minute.

With `CONFIG_WIFI_CFG_ENABLE_WEBUI=y` the setup page is the bundled Web UI
(about 16 KB gzipped, five languages) or [your own frontend](../guides/custom-webui.md).
Without it, the device serves a small built-in page with a scan list and an
SSID/password form. The same HTTP server carries the [REST API](../api/rest-api.md).

### BLE provisioning

Built on Espressif's `wifi_provisioning` component (`network_provisioning` on
ESP-IDF 6.x), so Espressif's mobile apps, `esp_prov` and the Espressif
provisioning SDKs work unchanged. The user stays on their own Wi-Fi network,
and the handshake can be encrypted (Security 1 with a proof-of-possession
code, or Security 2 with SRP6a). The library adds endpoints for its version,
capabilities and custom variables, and by default reboots the device after a
successful session.

### Improv WiFi

[Improv WiFi](https://www.improv-wifi.com/) is an open standard from ESPHome,
implemented inside this library.

- **BLE:** the user provisions from a web page in Chrome or Edge (Web
  Bluetooth) or from the ESPHome app. No app is needed on a desktop.
- **Serial:** the user provisions over the USB cable, which suits devices
  flashed from a web page: the same page can set up Wi-Fi right after
  writing the firmware.

### Choosing and combining methods

- **SoftAP** can run alongside any other method.
- **BLE provisioning and Improv BLE** are mutually exclusive at compile time:
  both want the BLE advertising slot and host stack. Pick the one that matches
  your users' client.
- **Improv Serial** combines with either BLE method, but not with the
  [serial CLI](../api/cli-commands.md): both want the console UART.

As a starting point:

| If your users… | Enable |
|---|---|
| Have any phone or laptop and no app | SoftAP |
| Use your mobile app or Espressif's | BLE provisioning, optionally with SoftAP as a fallback |
| Use ESPHome / Home Assistant, or flash from a web page | Improv BLE and/or Improv Serial, optionally with SoftAP |

The BLE methods add a Bluetooth stack to the firmware, which costs far more
flash than the SoftAP; the [Arduino guide](../arduino.md) lists measured sizes.

The REST API and the serial CLI can also add networks and variables. They are
configuration interfaces for your application and for development rather than
setup flows for end users; see [REST API](../api/rest-api.md) and
[CLI Commands](../api/cli-commands.md).

## Library options

Whichever methods you compile in, the same fields of `wifi_cfg_config_t`
decide when they start, when they stop, and what keeps running afterwards:

- [When provisioning starts](#when-provisioning-starts): `provisioning_mode`
- [Starting and stopping from the application](#starting-and-stopping-from-the-application): `wifi_cfg_start_provisioning()` / `wifi_cfg_stop_provisioning()`
- [After the device connects](#after-the-device-connects): `stop_provisioning_on_connect`, `provisioning_teardown_delay_ms`, `http_post_prov_mode`, reconnect handling, and the reboot after BLE provisioning

### When provisioning starts

The `provisioning_mode` field controls when ESP WiFi Config starts the
enabled provisioning methods by itself.

| Mode | Value | Behavior |
|---|---|---|
| `WIFI_PROV_ON_FAILURE` | 0 | Start provisioning when no networks are saved or all saved networks fail to connect. **The default**, supplied by `WIFI_CFG_DEFAULTS`. |
| `WIFI_PROV_WHEN_UNPROVISIONED` | 1 | Start provisioning only if no networks exist in NVS |
| `WIFI_PROV_MANUAL` | 2 | Never auto-start provisioning; the application calls `wifi_cfg_start_provisioning()` explicitly |
| `WIFI_PROV_ALWAYS` | 3 | **Deprecated, does nothing** — `wifi_cfg_init()` replaces it with `WIFI_PROV_MANUAL`. See note below. |

:::caution `WIFI_PROV_ALWAYS` is deprecated
Starting provisioning eventually calls `wifi_prov_mgr_start_provisioning()`, which calls `nimble_port_init()`. If the application has already initialised the BLE stack, that call fails — so the always-on path was never enabled. The enumerator is marked deprecated (naming it gives a compiler warning) and will be removed in 0.6.0; `wifi_cfg_init()` logs a warning and replaces it with `WIFI_PROV_MANUAL`. Use `WIFI_PROV_MANUAL` instead. To keep provisioning available while connected, call `wifi_cfg_start_provisioning()` after `wifi_cfg_init()`: it runs once the boot connection attempt finishes, and starting BLE network provisioning drops the station connection once (auto-reconnect re-joins).
:::

#### Choosing a mode

- **`WIFI_PROV_ON_FAILURE`** (recommended for most devices) — The device tries its saved networks first. If it can't connect to any of them, it opens provisioning so the user can reconfigure. This is the most common pattern for consumer IoT devices.

- **`WIFI_PROV_WHEN_UNPROVISIONED`** — Only provision on first boot. Once the user has configured at least one network, provisioning never starts automatically again. Use this for devices that should be configured once and left alone.

- **`WIFI_PROV_MANUAL`** — Full control. Provisioning only starts when your code calls `wifi_cfg_start_provisioning()` (e.g., on a button press or GPIO event). Use this when you have a physical provisioning trigger.

### Starting and stopping from the application

```c
esp_err_t wifi_cfg_start_provisioning(void);
esp_err_t wifi_cfg_stop_provisioning(void);
```

`wifi_cfg_start_provisioning()` starts every enabled provisioning interface — the SoftAP if `enable_ap`, the BLE interface and Improv if compiled in, and the HTTP provisioning handlers — exactly as the automatic modes do, so `stop_provisioning_on_connect` and `provisioning_teardown_delay_ms` apply. It works in any mode, and it is how to re-provision after `wifi_cfg_factory_reset()` without a restart:

```c
// "Forget WiFi" button
wifi_cfg_disconnect();
wifi_cfg_factory_reset();
wifi_cfg_start_provisioning();
```

Both calls are asynchronous: they return once the request is queued, and `WIFI_CFG_EVENT_PROVISIONING_STARTED` / `_STOPPED` mark completion. Either one cancels a pending teardown delay.

:::caution `wifi_cfg_start_ap()` is not provisioning
An AP started with `wifi_cfg_start_ap()` belongs to the application. It is not part of a provisioning session, so `stop_provisioning_on_connect` never stops it; stop it yourself with `wifi_cfg_stop_ap()`. Before `wifi_cfg_start_provisioning()` existed, `wifi_cfg_start_ap()` was the documented MANUAL trigger — code that relied on the AP going away after re-provisioning should switch.
:::

### Configuration example

```c
wifi_cfg_init(&(wifi_cfg_config_t){
    WIFI_CFG_DEFAULTS,
    // provisioning_mode is already WIFI_PROV_ON_FAILURE from the macro;
    // name it explicitly only when you want a different mode.
    .stop_provisioning_on_connect = true,
    .provisioning_teardown_delay_ms = 5000,
    .enable_ap = true,

    // BLE interfaces are enabled at compile time via Kconfig
    // (mutually exclusive — pick one):
    //   CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y  (ESP-IDF Wi-Fi Provisioning)
    //   CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y            (Improv standard)
});
```

### After the device connects

#### Provisioning teardown

When `stop_provisioning_on_connect` is `true`, the library stops AP/BLE/Improv after the STA obtains an IP address. The `provisioning_teardown_delay_ms` value (default: 0) adds a delay before teardown so the Web UI can display connection results to the user.

```
STA gets IP → wait provisioning_teardown_delay_ms
  → emit PROVISIONING_STOPPED
  → stop AP, BLE, Improv
  → transition HTTP per http_post_prov_mode
```

#### HTTP after provisioning

Controls the HTTP server after provisioning stops:

| Mode | Behavior |
|---|---|
| `WIFI_HTTP_FULL` | Keep the full HTTP server running (Web UI + API) |
| `WIFI_HTTP_API_ONLY` | Keep only REST API endpoints, remove Web UI and captive portal routes |
| `WIFI_HTTP_DISABLED` | Stop the HTTP server entirely |

#### Reconnect exhaustion

After a post-connect disconnect, the library retries up to `max_reconnect_attempts` times (0 = infinite). When attempts are exhausted:

| `on_reconnect_exhausted` | Value | Behavior |
|---|---|---|
| `WIFI_ON_RECONNECT_EXHAUSTED_RESTART` | 0 | Reboot the device via `esp_restart()`. **The default**, supplied by `WIFI_CFG_DEFAULTS`. |
| `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` | 1 | **Deprecated, does nothing** — `wifi_cfg_init()` replaces it with `max_reconnect_attempts = 0` (retry indefinitely). See note below. |

:::caution `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` is deprecated
The re-enter-provisioning path would call `wifi_prov_mgr_start_provisioning()` → `nimble_port_init()`, which fails when the application owns the BLE stack, so it was never enabled. The enumerator is marked deprecated and will be removed in 0.6.0; `wifi_cfg_init()` logs a warning and sets `max_reconnect_attempts = 0` instead, so the device keeps retrying with normal exponential backoff. Use `WIFI_ON_RECONNECT_EXHAUSTED_RESTART`, or leave `max_reconnect_attempts = 0` for indefinite retry.
:::

#### Reboot after BLE provisioning

When the BLE provisioning channel is enabled, the device reboots automatically once a session completes — both because `wifi_provisioning` does not expose a clean BLE-stack tear-down/rebuild path, and because a cold boot is the most reliable way to hand off from "BLE-owned" to "STA-owned" state. The reboot is governed by two fields on `wifi_cfg_prov_config_t`:

| Field | Default | Effect |
|---|---|---|
| `disable_reboot_on_provisioning_success` | `false` (reboot **on**) | Set true if the application handles the BLE/Wi-Fi handoff itself. |
| `reboot_max_wait_ms` | `0` → 15000 ms | Backstop window after `WIFI_PROV_EVT_CRED_SUCCESS` before the forced reboot. The actual reboot fires on whichever happens first: the BLE client disconnecting after `WIFI_PROV_EVT_CRED_RECV`, or this timer expiring. |

While reboot-on-success is active, `stop_provisioning_on_connect` / `provisioning_teardown_delay_ms` / `prov_ble.stop_after_success` are bypassed for the BLE flow — the reboot supersedes any in-place teardown. SoftAP and Improv flows still observe the in-place teardown lifecycle.

See [BLE Provisioning → Reboot on success](./ble-gatt.md#reboot-on-successful-provisioning) for the full discussion.
