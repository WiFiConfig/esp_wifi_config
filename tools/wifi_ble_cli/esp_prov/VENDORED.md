# Vendored esp_prov

This directory is a modified copy of ESP-IDF's provisioning client,
[`tools/esp_prov`](https://github.com/espressif/esp-idf/tree/release/v5.5/tools/esp_prov),
together with the generated protobuf modules it loads from
`components/protocomm/python` and `components/wifi_provisioning/python`.
ESP-IDF is Copyright Espressif Systems (Shanghai) CO LTD and licensed under
the Apache License 2.0, whose text is in [LICENSE](LICENSE). That license, not
the repository's MIT license, covers this directory.

Files not listed below are byte-identical to the ESP-IDF v5.5.3 tag. The
`esp_prov.py` entry point is not vendored; `../wifi_ble_cli.py` replaces it.

## Local changes

Each modified file except the emptied `__init__.py`, which has no content
left to annotate, also says so under its SPDX header.

| File | Change |
|---|---|
| `__init__.py` | Emptied: it re-exported `esp_prov.py`, which is not vendored. |
| `proto/__init__.py` | Loads the `_pb2` modules from this directory instead of `$IDF_PATH`. |
| `prov/wifi_ctrl.py` | Reset and reprovision return the device's status instead of raising; reprovision log text. |
| `prov/wifi_prov.py` | SSID and passphrase are sent as UTF-8. |
| `prov/wifi_scan.py` | `group_channels` defaults to 0 (all channels in one pass); result SSIDs are decoded as UTF-8. |
| `security/security1.py` | PoP is sent as UTF-8, and an empty PoP means none; comment typos. |
| `security/security2.py` | Refuses `sec_patch_ver` other than 1; username sent as UTF-8; requires a 12-byte device nonce. |
| `transport/ble_cli.py` | Matches the device by its advertised local name (macOS); asks BlueZ for a large MTU; endpoint names decoded as UTF-8; debug print removed. |
| `transport/transport_ble.py` | Fallback characteristic UUIDs use the endpoint's full 16-bit id. |
