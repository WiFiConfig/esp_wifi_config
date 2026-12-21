---
sidebar_position: 6
title: Reducing Footprint
description: ESP-IDF sdkconfig options that shrink a provisioning build — BLE host profile, protocomm security versions and Wi-Fi SoftAP support
---

# Reducing Footprint

This library's own Kconfig options decide what it compiles. Most of a BLE or
no-portal image, though, is ESP-IDF's Bluetooth host, Wi-Fi driver and
provisioning code, and ESP-IDF's defaults turn on features the library never
uses. The options below belong to ESP-IDF, so the library cannot set them for
you: put them in your application's `sdkconfig.defaults`. They do not apply to
Arduino builds, which use the core's precompiled configuration.

Savings are `.bin` sizes measured on the ESP32 with ESP-IDF 5.4.3; other
targets and versions differ somewhat.

## BLE host: peripheral only

Improv BLE and Network Provisioning act only as a BLE peripheral with a GATT
server. The library never scans for or connects to other BLE devices, never
uses a GATT client, and Improv never asks for pairing.

| Setup | Options | Saves |
|---|---|---|
| Improv BLE, NimBLE | `CONFIG_BT_NIMBLE_ROLE_CENTRAL=n`<br/>`CONFIG_BT_NIMBLE_ROLE_OBSERVER=n`<br/>`CONFIG_BT_NIMBLE_SECURITY_ENABLE=n` | 23 KB flash, 0.7 KB static RAM |
| Improv BLE, Bluedroid | `CONFIG_BT_GATTC_ENABLE=n`<br/>`CONFIG_BT_BLE_SMP_ENABLE=n` | 117 KB flash, 2.8 KB static RAM |
| Network Provisioning, NimBLE | `CONFIG_BT_NIMBLE_ROLE_CENTRAL=n`<br/>`CONFIG_BT_NIMBLE_ROLE_OBSERVER=n` | 8 KB flash |
| Network Provisioning, Bluedroid | `CONFIG_BT_GATTC_ENABLE=n` | 32 KB flash, 1 KB static RAM |

Turning off the NimBLE central role also turns off its GATT client.

With Bluedroid on any target but the ESP32, Improv BLE also needs
`CONFIG_BT_BLE_42_FEATURES_SUPPORTED=y` (it advertises with the legacy API).
ESP-IDF does not support BLE 4.2 and 5.0 features together, so set
`CONFIG_BT_BLE_50_FEATURES_SUPPORTED=n` as well unless the application uses
BLE 5.0 itself: on the ESP32-S3 that saves another 47 KB of flash
(`with_improv`, ESP-IDF 5.5).

`CONFIG_BT_NIMBLE_SECURITY_ENABLE=n` needs a library release newer than
0.5.0: with 0.5.0, Improv BLE on NimBLE fails to build without the security
manager (`-Werror=unused-value`). On 0.5.0, leave that line out.

Keep the security manager (`BT_NIMBLE_SECURITY_ENABLE`, `BT_BLE_SMP_ENABLE`)
for Network Provisioning: protocomm sets up pairing parameters, and
`CONFIG_WIFI_PROV_BLE_FORCE_ENCRYPTION` cannot work without it. With it off,
a phone that tries to pair is refused; Improv clients do not pair.

Keep all of them if the application uses the same BLE stack for anything of
its own as a central or GATT client, or over encrypted or bonded links, for
example after taking the stack over as the
[with_ble_deinit example](https://github.com/WiFiConfig/esp_wifi_config/tree/main/examples/with_ble_deinit)
does.

## Network Provisioning: one security version

ESP-IDF builds all three protocomm security schemes. A product that has
settled on one can drop the other two. For Security 1, the library default:

```kconfig
CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_0=n
CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_2=n
```

This saves about 8.5 KB. For Security 2, turn off versions 0 and 1 instead. If
`.prov_ble.security` names a version that is off, `wifi_cfg_init()` logs which
option to turn back on and returns `ESP_ERR_NOT_SUPPORTED`.

## No portal: Wi-Fi without SoftAP support

With `CONFIG_WIFI_CFG_ENABLE_SOFTAP=n` the Wi-Fi driver still carries its
access-point code. If the application runs no SoftAP of its own, drop that
too:

```kconfig
CONFIG_WIFI_CFG_ENABLE_SOFTAP=n
CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n
```

This saves about 46 KB on top of the portal's own saving. In library releases
newer than 0.5.0, `CONFIG_WIFI_CFG_ENABLE_SOFTAP` depends on
`CONFIG_ESP_WIFI_SOFTAP_SUPPORT`, so the second line alone also turns the
portal off, and the Web UI with it, without a warning. With 0.5.0 it fails to
link instead; set both.

## IRAM on the classic ESP32

None of the options above frees a useful amount of IRAM: the Bluetooth
controller and the Wi-Fi driver's IRAM code stay where they are. If an ESP32
build with Wi-Fi and BLE fails to link with `iram0_0_seg overflowed`, set
`CONFIG_FREERTOS_PLACE_FUNCTIONS_INTO_FLASH=y`, which frees about 11 KB; the
`with_ble` and `with_ble_deinit` examples do this for the ESP32. With Improv
Serial, see also
[the ring buffer note](../provisioning/improv-wifi.md#sharing-the-port-with-the-console).
