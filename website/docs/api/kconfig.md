---
sidebar_position: 5
title: Kconfig Options
description: Compile-time configuration options via menuconfig
---

# Kconfig Options

Configure via `idf.py menuconfig` → WiFi Config, or set in `sdkconfig.defaults`.

:::warning An assignment whose dependency is unmet is dropped silently
Several options below `depend on` another option. If you set one in
`sdkconfig.defaults` while its dependency is off, kconfig discards the
line **without a warning** and the build succeeds having configured
nothing — the symbol does not even appear in the generated `sdkconfig`.
The pairs that bite are `ENABLE_IMPROV_SERIAL` (needs `ENABLE_CLI` off),
`ENABLE_WEBUI` (needs `ENABLE_SOFTAP` on) and `ENABLE_SOFTAP` (needs
ESP-IDF's `CONFIG_ESP_WIFI_SOFTAP_SUPPORT` on). After changing a
fragment, confirm the symbol survived:

```bash
grep WIFI_CFG_ENABLE_IMPROV_SERIAL build/../sdkconfig
```
:::

## Core Options

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_MAX_NETWORKS` | 5 | Maximum number of saved networks |
| `CONFIG_WIFI_CFG_MAX_VARS` | 10 | Maximum number of custom variables |
| `CONFIG_WIFI_CFG_DEFAULT_RETRY` | 3 | Retries per network before moving to next |
| `CONFIG_WIFI_CFG_RETRY_INTERVAL_MS` | 5000 | Base retry interval in milliseconds |
| `CONFIG_WIFI_CFG_MAX_SCAN_RESULTS` | 20 | Maximum scan results returned by the scan API |
| `CONFIG_WIFI_CFG_HTTP_MAX_CONTENT_LEN` | 2048 | Maximum HTTP request body size in bytes |
| `CONFIG_WIFI_CFG_TASK_STACK_SIZE` | 4096 | Stack size in bytes for the WiFi Config task (not the captive DNS task, which has its own fixed 4 KB stack) |
| `CONFIG_WIFI_CFG_TASK_PRIORITY` | 5 | FreeRTOS priority for the WiFi Config and DNS tasks |
| `CONFIG_WIFI_CFG_HTTP_MAX_URI_HANDLERS` | 32 | Max URI handlers registered with the HTTP server — API(18) + WebUI(3) + captive(8) + reserve |

## Logging

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_LOG_LEVEL_<LEVEL>` (choice) | Same as the project | Highest log level compiled into the library: `NONE`, `ERROR`, `WARN`, `INFO` or `DEBUG` |

This sets `LOG_LOCAL_LEVEL` in the library's own source files only. Your
application, including the files that include `esp_wifi_config.h`, and every
other component keep the project's `CONFIG_LOG_MAXIMUM_LEVEL`. With the project
at Info, measured on ESP32 with ESP-IDF 5.4: Warning saves about 1.7–2.7 KB of
flash, Error about 3.7–6 KB and No output about 5.3–8.6 KB, depending on the
features enabled.

```text
# sdkconfig.defaults
CONFIG_WIFI_CFG_LOG_LEVEL_WARN=y
```

In `sdkconfig.defaults`, set one member of the choice to `y` as above. Kconfig
derives the numeric `CONFIG_WIFI_CFG_LOG_LEVEL` from it, so a line such as
`CONFIG_WIFI_CFG_LOG_LEVEL=2` is ignored without an error. The numeric form is
only for Arduino and PlatformIO build flags.

A line that is compiled out cannot be turned back on with
`esp_log_level_set()`. Below Info you lose the connection and provisioning
trail that bug reports need, and No output also hides the configuration errors
`wifi_cfg_init()` reports. Debug goes the other way: it compiles in the
library's debug lines without compiling in debug lines anywhere else. They
print once the runtime level is raised, for example with
`esp_log_level_set("*", ESP_LOG_DEBUG)`.

Once set, this option replaces `CONFIG_LOG_MAXIMUM_LEVEL` for the library in
both directions. The project-wide levers still shrink everything else:
`CONFIG_LOG_MAXIMUM_LEVEL`, and on ESP-IDF 5.5 and later `CONFIG_LOG_VERSION_2`,
which ESP-IDF recommends for smaller binaries. For Arduino, see
[Build options](../arduino.md#build-options).

## SoftAP Provisioning Portal

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_ENABLE_SOFTAP` | y | Build the SoftAP portal: the access point, the HTTP server and its REST API, the eight captive-portal handlers and the captive DNS responder |

Default `y`, matching the behaviour before the option existed. Set it to
`n` only when the device is provisioned exclusively over Improv Serial,
Improv BLE or Network Provisioning BLE — it saves roughly 20–28 KB of
flash depending on which transport remains, because dropping the last
user of the HTTP server takes cJSON and newlib's floating-point string
conversion with it.

With it off, `wifi_cfg_start_ap()`, `wifi_cfg_stop_ap()`,
`wifi_cfg_get_ap_status()`, `wifi_cfg_set_ap_config()`,
`wifi_cfg_get_ap_config()` and `wifi_cfg_stop_http()` still link and
return `ESP_ERR_NOT_SUPPORTED`, so application code keeps compiling;
`cfg.enable_ap` is ignored.

The portal needs the Wi-Fi driver's SoftAP support, so it depends on
ESP-IDF's `CONFIG_ESP_WIFI_SOFTAP_SUPPORT`: turning that off turns the portal
off too. With the portal off and no SoftAP of the application's own, set
`CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n` as well to drop the driver's access-point
code, about 46 KB more on the ESP32. See
[Reducing Footprint](../guides/reducing-footprint) for this and the BLE
options that shrink a provisioning build.

## CLI

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_ENABLE_CLI` | n | Enable serial console CLI commands |

## Web UI

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_ENABLE_WEBUI` | n | Serve a Web UI at `/`. **Requires `CONFIG_WIFI_CFG_ENABLE_SOFTAP`** — the Web UI is served by the portal's HTTP server |
| `CONFIG_WIFI_CFG_WEBUI_SOURCE` (choice) | `EMBEDDED` | Where the Web UI files come from. Exactly one of the three below is set. Requires `CONFIG_WIFI_CFG_ENABLE_WEBUI` |
| `CONFIG_WIFI_CFG_WEBUI_SOURCE_EMBEDDED` | y | The library's bundled Preact UI, linked into the firmware |
| `CONFIG_WIFI_CFG_WEBUI_SOURCE_APPLICATION` | n | The application embeds its own UI and registers `wifi_cfg_webui_set_asset_provider()`. Nothing embedded by the library |
| `CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM` | n | Serve from `CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH` on LittleFS/SPIFFS. Nothing embedded by the library |
| `CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH` | "" | Mount point for the filesystem source, e.g. `"/littlefs"`. Must be set with `SOURCE_FILESYSTEM`; the component CMake fails the build if it is set with any other source (it used to be what selected the filesystem mode) |

## Network Provisioning (BLE)

Only two Kconfig symbols gate Network Provisioning — everything else
(security version, PoP, device name template, SRP6a username,
auto-reset behaviour, retry threshold) is plain runtime configuration
on `wifi_cfg_prov_config_t`. See [C API → `.prov_ble`](./c-api#prov-network-provisioning).

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING` | n | Enable ESP-IDF Wi-Fi/Network Provisioning manager |
| `CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE` | y | Use the BLE scheme (currently the only transport supported by this library) |

## Improv WiFi

| Option | Default | Description |
|---|---|---|
| `CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE` | n | Enable Improv BLE transport. Requires Bluetooth (`CONFIG_BT_ENABLED` with Bluedroid or NimBLE) and is mutually exclusive with `CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING` |
| `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` | n | Enable Improv Serial transport. **Mutually exclusive with `CONFIG_WIFI_CFG_ENABLE_CLI`** |
| `CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG` | y | Answer on the chip's built-in USB-Serial-JTAG port while a computer is connected to it, and on the UART otherwise. Only on chips with that port (ESP32-S3, C3, C5, C6). Requires `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` |
| `CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM` | 0 | UART port for Improv Serial; on chips with a built-in USB port, used while no computer is connected to it. Requires `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` |
| `CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD` | 115200 | Baud rate for Improv Serial. Requires `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` |

Improv Serial and the CLI cannot coexist: both want to own the console
UART — the CLI prints human-readable output via `esp_console` while
Improv Serial frames binary bytes on the same stream. Enabling the CLI
makes `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` unsettable, and any
assignment to it is dropped without a warning.

Improv Serial holds its port only while provisioning is open: it installs
the port's driver when provisioning opens and removes it when provisioning
closes, unless the application installed that driver itself (on UART1 or
UART2, whose pins the application routes, Improv keeps the driver it
installed). The ESP-IDF
console can share the port (UART0 is the default for both). While Improv
holds a driver it installed, console output goes through that driver, so each
Improv frame goes out whole and log lines fall between frames, where Improv
clients skip them; boot and panic messages still bypass the driver. For a port
that carries only Improv frames, disable the console
(`CONFIG_ESP_CONSOLE_NONE=y`) or move it to a port Improv does not use. See
[Improv WiFi](../provisioning/improv-wifi.md#which-port-improv-serial-uses)
for how the port is chosen.

## Common sdkconfig.defaults Combinations

### Basic WiFi (no extra features)

```kconfig
# No extra config needed — defaults work
```

### WiFi + Web UI

```kconfig
CONFIG_WIFI_CFG_ENABLE_WEBUI=y
```

### WiFi + your own Web UI embedded in the firmware

```kconfig
CONFIG_WIFI_CFG_ENABLE_WEBUI=y
CONFIG_WIFI_CFG_WEBUI_SOURCE_APPLICATION=y
```

The application registers `wifi_cfg_webui_set_asset_provider()`; see the
[Custom Web UI guide](../guides/custom-webui).

### WiFi + Network Provisioning over BLE (NimBLE, recommended)

```kconfig
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE=6144
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```

Pair this sdkconfig with the runtime parameters (security version, PoP,
etc.) in your `wifi_cfg_init()` call — see the [C API
reference](./c-api#prov-network-provisioning).

### WiFi + Network Provisioning over BLE (Bluedroid)

```kconfig
CONFIG_BT_ENABLED=y
CONFIG_BT_BLUEDROID_ENABLED=y
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```

### WiFi + Improv BLE Only

```kconfig
CONFIG_BT_ENABLED=y
CONFIG_BT_BLUEDROID_ENABLED=y
CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```

### WiFi + Improv Serial + Network Provisioning BLE

```kconfig
# Improv Serial is independent of BLE and safe to combine with Network Provisioning.
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y
CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y
CONFIG_ESP_CONSOLE_NONE=y   # optional; without it the console shares Improv's port
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```

### Improv Serial only, portal compiled out

The smallest useful build: provisioned over Improv Serial, with the
SoftAP portal, REST API and captive DNS left out of the image entirely.

```kconfig
CONFIG_WIFI_CFG_ENABLE_SOFTAP=n
CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n   # optional; only if the application runs no SoftAP itself
CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y
CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM=0
CONFIG_ESP_CONSOLE_NONE=y   # optional; without it the console shares Improv's port
```

### Everything that can coexist (WebUI + Network Provisioning + Improv Serial)

```kconfig
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_WIFI_CFG_ENABLE_WEBUI=y
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y
CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y
CONFIG_ESP_CONSOLE_NONE=y   # optional; without it the console shares Improv's port
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```

Note the absence of `CONFIG_WIFI_CFG_ENABLE_CLI`. Adding it would not
produce a build with both the CLI and Improv Serial — it would silently
drop `CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` and give you a firmware with
no serial provisioning at all. To get the CLI instead, swap the two:

```kconfig
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_WIFI_CFG_ENABLE_CLI=y
CONFIG_WIFI_CFG_ENABLE_WEBUI=y
CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING=y
CONFIG_WIFI_CFG_NETWORK_PROVISIONING_BLE=y
CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y
```
