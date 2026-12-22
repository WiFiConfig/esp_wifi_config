# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/), and this project adheres to [Semantic Versioning](https://semver.org/).


## [0.5.1] — 2026-12-22 - Security fixes and a smaller footprint

### Security

- Captive DNS: a crafted query from any client on the SoftAP (open by
  default) could make the responder write past the end of its reply buffer
  on the DNS task's stack, read past its receive buffer, and send back stale
  bytes from earlier replies to other clients. Queries are now parsed with
  every label bounded to the packet, and compressed or malformed names are
  dropped.
- Captive DNS: the responder no longer answers DNS responses, non-standard
  opcodes, or queries with other than one question. Answering responses let
  a single packet spoofed from the access point's own port 53 make it answer
  its own replies in an endless loop until the portal stopped.
- Fallback portal page (served at `/` when `CONFIG_WIFI_CFG_ENABLE_WEBUI=n`,
  the ESP-IDF default): scan-result SSIDs, and the status and connect messages, were
  inserted with `innerHTML`. A nearby access point broadcasting an SSID such
  as `<img src=x onerror=…>` could therefore run script on the portal's
  origin, which with HTTP auth off (the default) can call the REST API: save
  networks, connect, factory reset. All such text is now set with
  `textContent`. Selecting a network whose SSID contains quotes now also
  fills the SSID field correctly.
- Improv BLE: RPCs written while provisioning is stopped are no longer
  executed. In service-only mode the Improv service stays reachable outside a
  provisioning session, and a client could send Wi-Fi settings, which Improv
  does not authenticate, at any time. On Bluedroid, a stop that raced the
  advertising setup could also leave Improv advertising after provisioning
  stopped; the advertising chain now checks that it is still wanted.

### Added

- `CONFIG_WIFI_CFG_LOG_LEVEL_<LEVEL>` (menuconfig: WiFi Config → Library log
  verbosity) sets the compile-time log level of this library's own sources
  only. The application, including files that include `esp_wifi_config.h`,
  and every other component keep the project's level. Warning saves about
  1.7–2.7 KB of flash, Error about 3.7–6 KB and No output about 5.3–8.6 KB
  on the benchmark images; No output also hides the configuration errors
  `wifi_cfg_init()` reports. Debug compiles in the library's debug lines and
  nobody else's; they still need the runtime level raised. On Arduino and
  PlatformIO, pass `-DCONFIG_WIFI_CFG_LOG_LEVEL=0..4` as a build flag. The
  default (same as the project) changes nothing.

### Changed

- Smaller builds across the board. On the benchmark images (-Os) the
  application binary is 4.7–9.0 KB smaller than with 0.5.0, IRAM use is
  1.3 KB lower and static RAM 0.3–1.4 KB lower, before any of the opt-in
  options below, and the library context takes about 1.8 KB less heap. The
  entries below give each change's share. Savings at the ESP-IDF default
  -Og can be smaller.
- The undocumented HTTP Basic-auth override read from NVS (keys `auth_user`
  / `auth_pass` in the `wifi_cfg` namespace) is deprecated and will be
  removed in 0.6.0. It still fills in whichever of `cfg.http.auth_username`
  / `auth_password` is left NULL, and with `enable_auth` on,
  `wifi_cfg_init()` now logs a warning when the keys change the credentials.
  The library never wrote these keys. See `MIGRATION.md`.
- `WIFI_PROV_ALWAYS` and `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` are
  deprecated and will be removed in 0.6.0: naming either now draws a
  `-Wdeprecated-declarations` warning. Neither has done anything since 0.1.0.
  `wifi_cfg_init()` now replaces them once, with `WIFI_PROV_MANUAL` and with
  `max_reconnect_attempts = 0`, and logs one short warning instead of
  repeating it at boot and on every reconnect exhaustion. As a result,
  `wifi_cfg_stop_http()` no longer refuses under the never-active "reconnect
  constraint", HTTPD auto-teardown now applies to `WIFI_PROV_ALWAYS` as it
  does to `WIFI_PROV_MANUAL`, and the BLE `esp-wifi-config-network-policy`
  endpoint reports `manual` and `max_reconnect_attempts: 0` for such configs.
  About 0.5–0.6 KB less flash in every image. See `MIGRATION.md`.
- The library no longer uses FreeRTOS software timers. The
  `provisioning_teardown_delay_ms` teardown is now a deadline in the manager
  task, and the BLE-provisioning reboot backstop is an `esp_timer` that hands
  the restart to the default event loop (handlers registered there for
  `ESP_EVENT_ANY_BASE` see one private event just before that reboot). In
  ESP-IDF builds where nothing else uses FreeRTOS timers, FreeRTOS
  `timers.c` and the "Tmr Svc" task are no longer linked: about 1.3 KB less
  IRAM, 1.5–1.7 KB less flash, about 320 B less static RAM, and an estimated
  2.4 KB more free heap at boot. With `CONFIG_FREERTOS_USE_TRACE_FACILITY=y`
  the event-group code links the timer task anyway, and Arduino builds with
  that option on; there the saving is about 0.2 KB of flash.
- The library context takes 1,144 bytes of heap instead of 2,936 with
  default settings (1,048 with the SoftAP portal compiled out). The
  custom-variable table (160 bytes × `CONFIG_WIFI_CFG_MAX_VARS`) stays
  allocated only while variables are stored: `wifi_cfg_init()` frees it when
  none are loaded, and `wifi_cfg_set_var()` allocates it on first use, so
  both can now also return `ESP_ERR_NO_MEM` for it. The live SoftAP config no
  longer keeps a second copy, and four unused fields are gone.
  `wifi_cfg_scan()` allocates driver records only for the results it returns
  (at most `CONFIG_WIFI_CFG_MAX_SCAN_RESULTS` × 92 bytes), not one per access
  point in range.
- The HTTP API no longer keeps its route paths in an 896-byte static table;
  they are built on the stack when routes are registered and unregistered
  (esp_http_server keeps its own copy). Builds with the SoftAP portal have
  896 B less static RAM and 0.2–0.5 KB less flash, the flash mostly from
  checking API access in one place for every route and a packed
  content-type table.
- The context lock helpers, the saved-network and variable lookups and their
  write paths, and the init-failure logs (printed text unchanged) are each
  defined once. The SoftAP IP config is parsed with `ip4addr_aton()`, so
  lwIP's IPv6 address parser is no longer linked, and the BLE provisioning
  version endpoint takes the chip name from `CONFIG_IDF_TARGET`. About
  1.2–1.5 KB less flash in builds with the portal and 0.4 KB without; less at
  -Og, or in applications that already link `inet_pton`.
- `wifi_cfg_init()` returns the error instead of aborting the application
  when erasing a truncated NVS partition fails. In the Bluedroid BLE backend,
  a failed Classic-BT memory release is reported as a BT controller init
  failure instead of aborting.
- Arduino: `ESPWiFiConfig::connected()` now returns `wifi_cfg_is_connected()`.
  It no longer builds a full status snapshot on each call, and it reports
  connected as soon as the IP is up, consistent with
  `wifi_cfg_wait_connected()`.
- The built-in fallback portal page is now stored gzip-compressed and sent
  with `Content-Encoding: gzip`, saving about 1.7 KB of flash in every
  SoftAP build without the Web UI. Its source moves to
  `src/esp_wifi_config_fallback_page.html`; `tools/generate_arduino_assets.py`
  turns it into the checked-in `src/esp_wifi_config_fallback_page.h`, and
  `--check` verifies the header is current. The page is sent gzipped
  whatever the request's `Accept-Encoding`; see `MIGRATION.md`.
- The captive DNS responder builds its answer in place in one 287-byte
  buffer, where it used two 512-byte buffers plus a 64-byte name copy. Its
  stack frame drops from about 1.1 KB to under 400 bytes, and flash by about
  0.1 KB. The DNS task now has its own fixed 4 KB stack:
  `CONFIG_WIFI_CFG_TASK_STACK_SIZE` sizes only the manager task. See
  `MIGRATION.md`. The debug-level "DNS query" log shows the full name, with
  any non-printable byte shown as '?'.
- Improv: RPC results are packed in place rather than copied through a
  257-byte staging buffer, the device-info chip name is fixed at build time,
  and the protocol core calls the built-in transports directly instead of
  keeping a callback registry (the internal
  `wifi_cfg_improv_register_state_cb()` is gone). Improv images are
  0.4–0.5 KB smaller in flash, and peak stack while sending a result is up to
  about 400 bytes lower. Nothing changes on the wire. The Improv Serial
  "released" log line no longer names the port.
- Improv BLE: the RPC command task now runs only while provisioning is
  active, returning about 4.4 KB of heap on a device that is not
  provisioning. Stop and deinit now wait for an in-flight RPC to finish
  instead of deleting the task mid-command; that includes a Wi-Fi scan and
  the application's `on_identify` callback. The NimBLE GATT table and the
  Bluedroid advertising structs now live in flash (192 B and 144 B less
  DRAM), and the NimBLE GAP handler no longer handles the pairing, bond and
  passkey events the Improv service never uses (about 0.8 KB less flash).
  Bluedroid Improv images grow by about 0.1 KB for the per-session task.
  On NimBLE, the notification error lines read "Notification …" instead of
  "RPC result …", and they now cover the state and error notifications,
  which used to fail silently, so a notification that loses a race with a
  disconnect can log an error. See `MIGRATION.md`.
- On ESP-IDF builds at the default log level (`CONFIG_LOG_MAXIMUM_LEVEL` =
  INFO), 41 internal INFO log lines are now DEBUG, saving about 0.9–2.0 KB of
  flash. Arduino and PlatformIO builds are unaffected: their precompiled log
  level is already ERROR. The lines cover manager task start/stop, HTTP
  handler (un)registration, NVS load/save, Wi-Fi and IP event lines that
  ESP-IDF already prints ("STA connected to", "Got IP", "Station connected
  to AP"), Improv RPC and state tracing, NimBLE MTU, the provisioning
  teardown firing, and prov-mgr init/deinit. Milestones stay at INFO: init,
  provisioning start/stop and the scheduled teardown, Starting/Stopping AP,
  Connecting to / Connected to / Already connected to, network changes,
  auto-reconnect, NimBLE client connect/disconnect, and credentials
  received. See `MIGRATION.md` to get the demoted lines back.
- The warning for an event that could not be posted now logs the numeric
  `wifi_cfg_event_t` id instead of its name, so `wifi_cfg_event_name()` and
  its name table are no longer linked unless the application calls it (about
  300 B of flash). The `wifi_cfg_init()` messages for a zero retry interval
  and for `max_retry_per_network == 0` are shorter (about 240 B).
- `CONFIG_WIFI_CFG_ENABLE_SOFTAP` now depends on ESP-IDF's
  `CONFIG_ESP_WIFI_SOFTAP_SUPPORT`. Turning SoftAP support off now turns the
  portal off, where the build used to fail to link.
- The `with_improv` and `with_ble` examples turn off BLE host features the
  library never uses: the GATT client and central/observer roles, and for
  Improv the security manager. This saves about 132–138 KB of flash for
  `with_improv` with Bluedroid on ESP32/ESP32-S3, and 9–15 KB for `with_ble`.
  `with_improv` also turns off BLE 5.0 features, which ESP-IDF does not
  support alongside the BLE 4.2 legacy advertising Improv uses; that saves
  another 47 KB on the ESP32-S3.
- The ESP Component Registry package now ships only what an ESP-IDF build
  and the IDF examples use. It no longer includes the docs site sources,
  `tools/` (BLE CLI, test server, asset generator), the host tests, the
  frontend sources, the Arduino sketches, or `library.json` /
  `library.properties`; those remain on GitHub. The package drops from
  651 KB to 266 KB (261 to 111 files). The release workflow now checks that
  every source, header and IDF example file is in the package unchanged.
- Examples: removed the redundant `EXTRA_COMPONENT_DIRS` (each example
  already declares the component in `main/idf_component.yml`) and the stale
  `idf >=5.0.0` constraints. The README and docs example lists now include
  `with_webui_app_assets` and `with_shared_httpd`.
- CI: the host tests (JSON writer, URI decoder, redirect URL, captive DNS
  answer, Arduino ownership, asset check) run once in a new Host Tests
  workflow, instead of the two Arduino checks running in every Build Arduino
  cell. The C host tests were not run by any workflow before.
- CI: Build Examples also builds `with_ble`, `with_cli`, `with_improv` and
  `with_webui` for the ESP32-C6 with `CONFIG_COMPILER_OPTIMIZATION_PERF`
  (-O2).

### Fixed

- A `provisioning_teardown_delay_ms` shorter than one FreeRTOS tick (1–9 ms
  at the default 100 Hz) no longer trips a FreeRTOS assert in the timer
  task. A pending provisioning teardown can no longer be lost when the
  manager queue is full, and a teardown that came due just as
  `wifi_cfg_start_provisioning()` was called no longer stops the session the
  application had just asked for.
- Bluedroid BLE backend: `wifi_cfg_deinit()` no longer disables and
  deinitialises a BT controller that the application initialised.
- `POST /networks` and BLE provisioning add or update a network in one
  locked step, and `wifi_cfg_connect()` no longer reads the saved network
  after releasing the lock.
- `WIFI_CFG_EVENT_VAR_CHANGED` for an updated variable carried uninitialised
  stack bytes, so a 31-character key or a value of 127+ characters arrived
  unterminated.
- A disconnect from a connected 32-character SSID now clears the connected
  bit in the event handler as well as in the manager task.
- Web UI: `.json` files from the filesystem source, or from an asset provider
  that leaves `content_type` NULL, are now served as `application/json`.
  They used to be served as `application/javascript`.
- `wifi_cfg_deinit()` no longer asks esp_http_server to remove API routes the
  library had not registered, or had already removed. Before, each of the 18
  routes logged a "handler not found" warning, and an application handler on
  the same path could be removed.
- Captive DNS replies to EDNS0 queries were malformed (ARCOUNT=1 with the OPT
  record overwritten by the answer). Replies now carry NSCOUNT=ARCOUNT=0.
- Improv BLE on NimBLE now builds with `CONFIG_BT_NIMBLE_SECURITY_ENABLE=n`.
  It used to fail with `-Werror=unused-value`.
- The library now builds with `CONFIG_COMPILER_OPTIMIZATION_PERF` (-O2).
  GCC raised `-Wstringop-truncation` on its bounded `strncpy()` calls, which
  truncate on purpose, and ESP-IDF's `-Werror` stopped the build on most
  targets. The component now turns that warning off for its own sources.
- Improv BLE on Bluedroid without `CONFIG_BT_BLE_42_FEATURES_SUPPORTED` now
  stops with a compile error that names the option, instead of failing to
  link (undefined `esp_ble_gap_start_advertising`). Its advertising uses the
  legacy (BLE 4.2) GAP API, which ESP-IDF builds by default only for the
  ESP32; the Kconfig help now says to set it.
- `wifi_cfg_init()` now logs which
  `CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_n` to enable when the
  selected Network Provisioning security version is compiled out. It used to
  return `ESP_ERR_NOT_SUPPORTED` silently.
- A failed Bluedroid Improv GATT attribute table now logs an error instead
  of nothing.
- README links into the docs now point at wificonfig.com, so they work on
  the registry and PlatformIO pages.
- `tools/wifi_ble_cli`: added the Apache-2.0 license text and a list of
  local changes for the vendored, modified `esp_prov` copy.

### Documentation

- New "Reducing Footprint" guide covering the ESP-IDF options that shrink
  BLE and no-portal builds: the BLE host peripheral-only profile (up to
  117 KB with Bluedroid on the ESP32), one protocomm security version (about
  8.5 KB), and `CONFIG_ESP_WIFI_SOFTAP_SUPPORT=n` for no-portal builds
  (about 46 KB).
- The `wifi_cfg_config_t` doxygen for `max_retry_per_network`,
  `retry_interval_ms` and `retry_max_interval_ms` no longer claims that 0
  selects the default.
- HTTP server sharing guide: the auto-teardown table said a library-owned
  server stays up in `WIFI_PROV_MANUAL`. The library has always stopped it
  there, as it does for `WIFI_PROV_WHEN_UNPROVISIONED`.
- Docs site: no longer advertises a nonexistent social-card image
  (og:image / twitter:image returned 404), and the unused Docusaurus template
  assets are removed.

## [0.5.0] — 2026-12-20 - Manual provisioning, ESP32-C5, Improv Serial over USB

### Added

- `wifi_cfg_start_provisioning()` / `wifi_cfg_stop_provisioning()`: public
  start and stop for the provisioning session — every enabled interface
  (SoftAP if `enable_ap`, BLE / Improv, the HTTP provisioning handlers) —
  with `stop_provisioning_on_connect` and `provisioning_teardown_delay_ms`
  applying as they do to an automatic start. This is the trigger
  `WIFI_PROV_MANUAL` always promised, and the way to re-provision after
  `wifi_cfg_factory_reset()` without restarting. Both are asynchronous (the
  work runs on the library's task) and cancel a pending teardown delay. The
  internal functions that previously had these names are now
  `wifi_cfg_prov_orchestrate_start()` / `_stop()`; code that declared the
  private symbols itself now gets the public `esp_err_t` versions.
- `wifi_cfg_config_t.sta_min_auth_mode`: opt-in to joining WEP and WPA(v1)
  networks (#6). Left at zero (the default) nothing changes: ESP-IDF demands
  WPA2 or better for any password of 8+ characters, so such routers are
  skipped with disconnect reason 211. `WIFI_AUTH_WPA_PSK` allows WPA(v1),
  `WIFI_AUTH_WEP` allows WEP too; open networks are unaffected. Lowering it
  weakens downgrade protection, and the first connect made by the BLE
  provisioning manager is not covered. `wifi_cfg_init()` rejects
  out-of-range values.
- ESP32-C5 support. `esp32c5` is a component target, and Improv device info
  and the BLE provisioning version string report the chip. Scans on the C5
  wait up to 25 s instead of 10 s, since an all-band scan can spend that long
  on passive 5 GHz/DFS channels. On ESP-IDF before 5.5 with BLE provisioning
  compiled in, a C5 scan cannot finish 5 GHz while Bluetooth is running
  (Espressif IDFGH-15407): while BLE is active, `wifi_cfg_scan()` and the BLE
  provisioning session limit the radio to 2.4 GHz and restore the
  application's band mode afterwards, and the build prints a warning. 5 GHz
  networks entered by hand still connect. ESP-IDF 5.5+ scans both bands.
- Improv Serial on the chip's built-in USB port
  (`CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG`, default on). On chips
  with a USB-Serial-JTAG port (ESP32-S3, C3, C5, C6), Improv Serial answers on
  that port while a computer is connected to it, and on the configured UART
  otherwise. "Connected" means the port is receiving USB start-of-frame
  packets from a host; a charger or power bank does not count. The port is
  chosen when provisioning opens and re-checked four times a second while it
  stays open, and Improv moves if the answer changes. Boards such as the Seeed
  XIAO, M5StickC S3 and LilyGO T-Display S3 wire their USB connector only to
  the built-in port, so ESP Web Tools could flash them over the cable but not
  provision them. Turn the option off if the application uses the built-in
  USB port for something else while provisioning is open, or to keep Improv on
  the UART on a board with both ports connected to a computer. With it on,
  ESP-IDF's USB connection monitor runs a small check every FreeRTOS tick; it
  is already present whenever the console uses the USB port, which is the
  ESP-IDF default on these chips (as the secondary console). ESP32 and
  ESP32-S2 are UART only. Arduino builds are unchanged and use the configured
  `Stream`.

### Changed

- **Breaking:** Improv no longer sends a redirect URL unless one is
  configured. The new `wifi_cfg_improv_config_t.redirect_url` (default NULL)
  is sent after Send WiFi Settings succeeds and in the serial Request Current
  State reply, over BLE and Serial alike; the first `{ip}` becomes the
  station IPv4 address and the rest is literal (`"http://{ip}:8080/setup"`,
  `"http://mydevice.local/"`). Previously `"http://<ip>"` was always sent,
  so clients showed a link even on firmware with no HTTP server. Firmware
  that wants the old link sets `redirect_url = "http://{ip}"`. A URL too long
  for the transport's reply payload (on BLE, the negotiated MTU) is now
  omitted with a warning instead of reaching the client truncated. See
  `MIGRATION.md`.
- Improv Serial holds its port only while provisioning is open (ESP-IDF).
  The UART driver used to be installed by `wifi_cfg_init()` and never
  removed. Now the driver for the chosen port is installed when provisioning
  opens and removed when it closes, and on `wifi_cfg_deinit()`. If the
  application had already installed that driver itself, Improv uses it as it
  is, including its baud rate, and leaves it installed. An application that
  relied on the library's UART driver being present after `wifi_cfg_init()`
  or after provisioning closes now has to install the driver itself. On
  UART1 or UART2, whose pins the application routes, Improv keeps a driver
  it installed, because removing it would undo that routing.

### Fixed

- The SoftAP never stopped after re-provisioning (#7). An application that
  reset with `wifi_cfg_disconnect()` + `wifi_cfg_factory_reset()` +
  `wifi_cfg_start_ap()` got an AP that was not part of a provisioning
  session, so `stop_provisioning_on_connect` never tore it down. Use
  `wifi_cfg_start_provisioning()` instead. `wifi_cfg_start_ap()` keeps its
  behaviour — the AP it starts belongs to the application — and is now
  documented that way; the docs that named it as the `WIFI_PROV_MANUAL`
  trigger now name `wifi_cfg_start_provisioning()`.
- Improv Serial RPC 0x02 ran Identify. That is its meaning only on BLE; on
  serial it is Request current state, which flashers poll. Every poll fired
  `on_identify` and sent an empty Identify result, and the state packet the
  client wanted came only as a side effect of clearing the error state. It
  now answers with the current state and, once provisioned, an RPC result
  carrying the device URL, and leaves the error state as it is. BLE's 0x02 is
  unchanged.
- A Wi-Fi scan that timed out was left running, so its late scan-done event
  could arrive during the next scan and end that request's wait early. A
  timed-out scan is now stopped.
- The `with_improv` example builds for the ESP32-C6. With Bluedroid it
  overflowed the 1.5 MB app partition by about 116 KB; it now uses NimBLE on
  the C6, as it already did on the C5. CI builds the examples for the C6.
- Improv Serial no longer re-routes the console UART's pins (ESP-IDF). With
  Improv on UART0, it routed UART0 to its default pins even when UART0 was
  the console, which moved a console configured on custom pins.
- Improv Serial and the ESP-IDF console can share a port (ESP-IDF). The
  console writes straight to the port unless it is routed through a driver,
  so with the console on Improv's UART (UART0 for both by default) a log line
  could land in the middle of an Improv frame. Now, when Improv installs the
  driver for a port the console also uses (the console UART, or
  USB-Serial-JTAG as primary or secondary console), it routes console output
  through that driver while it holds it and switches it back when it releases
  it. Each Improv frame goes out whole, and log lines fall between frames,
  where Improv clients such as ESP Web Tools skip them. Boot and panic
  messages still bypass the driver. The console no longer has to be disabled
  or moved; `CONFIG_ESP_CONSOLE_NONE` or a console on another port remain the
  options for a port that carries only Improv frames. The
  `WIFI_CFG_ENABLE_IMPROV_SERIAL` Kconfig help, which said nothing about the
  console before, now describes this.
- After `wifi_cfg_deinit()` on a NimBLE stack the application owns
  (service-only mode), the board still answered active scans with the
  library's name: the scan response holding `ESP32-WiFi-xxxxxx` stayed in the
  controller, so an app that set only its own advertising data (as
  `examples/with_ble_deinit` does) showed up on phones under the library's
  name. Deinit also set the GAP device name to the library's name. Deinit now
  clears the scan response and restores the GAP name the application had
  before `wifi_cfg_init()`.
- `examples/with_ble_deinit` printed "WiFi not connected" every 10 s while
  connected. After `wifi_cfg_deinit()` the library's status calls have no
  state to report from, so the example now asks the WiFi driver, and prints
  the `WiFi: <ssid> (<quality>%)` line its README shows. Its log also named a
  `0xFFE0` service that no longer exists; it now says the Improv service.
- `examples/basic` README gave the setup network as "ESP32-Setup". The
  example names it `ESP_XXXXXX` from the board's MAC address.

## [0.4.1] — 2026-09-19 - BLE credential persistence

### Fixed

- **BLE provisioning:** credentials were written to the saved-network list
  as soon as the client sent them (`WIFI_PROV_EVT_CRED_RECV`), before the
  device had tried to connect. A mistyped password or an SSID that was not in
  range therefore became a permanent entry in the reconnect list, and the
  device would keep retrying it on every boot. The library now holds the
  candidate and saves it only once the provisioning manager reports
  `WIFI_PROV_EVT_CRED_SUCCESS`; a `CRED_FAIL` discards it so the next attempt
  starts clean. One exception: with reboot-on-success active, a BLE client
  that disconnects after sending credentials but before the connection is
  confirmed triggers a reboot, and the candidate is saved unverified on that
  path so it is not lost across the restart (the pre-existing behaviour for
  that window).
- `handler_simple_page()` was defined unconditionally but only used with the
  Web UI off, so every `CONFIG_WIFI_CFG_ENABLE_WEBUI=y` build emitted an
  unused-function warning from the component. It is now guarded on the same
  symbol as its only caller.
- **Docs:** the ESP32-H2 was listed as a supported target in the README, the
  docs site and `examples/basic`, and as a `targets:` entry in
  `idf_component.yml`. It has no WiFi radio, so the library cannot run on it.
  Removed everywhere it was claimed; the AI onboarding guides already gated
  on it and now no longer offer it as a choice either.
- Arduino library metadata and the BLE version endpoint now report the same
  release version as the ESP-IDF and PlatformIO manifests.

## [0.4.0] — 2026-09-13 - Application-provided Web UI

### Added

- `wifi_cfg_webui_set_asset_provider()`: the application supplies the Web UI
  bytes and the library keeps owning the routes, captive-portal redirects and
  provisioning lifecycle. Lets a product embed a customised or wholly
  different frontend in its own firmware image (`EMBED_FILES`,
  `board_build.embed_files`, a generated header) so it ships with every OTA,
  with no filesystem partition. Consulted first in every Web UI mode, so it
  can also override single files of the embedded or filesystem UI. Returns
  `ESP_ERR_NOT_SUPPORTED` when the Web UI is compiled out.
- `CONFIG_WIFI_CFG_WEBUI_SOURCE_APPLICATION`: Web UI mode in which the library
  links in no frontend of its own and the provider is the only source.
- `examples/with_webui_app_assets/`: a vanilla-JS UI embedded by the
  application and served through the provider.

### Changed

- **Breaking (Kconfig):** the Web UI source is the `CONFIG_WIFI_CFG_WEBUI_SOURCE`
  choice (`EMBEDDED` default, `FILESYSTEM`, `APPLICATION`) instead of being
  inferred from whether `CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH` is empty. Projects
  serving from a filesystem add `CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM=y`;
  the component CMake fails the configure step with the exact line to add
  when the path is set without it. See `MIGRATION.md`.
- The C side now reads the Web UI mode from `CONFIG_WIFI_CFG_WEBUI_SOURCE_*`
  directly. The CMake-fed define is renamed `WIFI_CFG_WEBUI_EMBED_FILES` and
  only says whether the embedded bytes arrived as `EMBED_FILES` linker
  symbols; without it the embedded mode uses `src/arduino/webui_assets.h`.
  That header is what Arduino already linked, and it now serves PlatformIO
  ESP-IDF builds too, where the component CMake does not run.
- `esp_wifi_config_webui.c` compiles unconditionally (it carries the
  not-supported stub); Web UI code inside it is still gated on
  `CONFIG_WIFI_CFG_ENABLE_WEBUI`.

### Fixed

- PlatformIO ESP-IDF builds with the Web UI on and no custom path served 404
  for every page: nothing ran the component CMake, so neither `EMBED_FILES`
  nor the define that enabled the embedded asset table ever fired. The
  embedded mode now falls back to the generated C-array header in that case.

## [0.3.2] — 2026-09-13 - Web UI translations and connection feedback

### Added

- Embedded Web UI is translated into English, German, Spanish, French and
  Vietnamese, with a language selector that follows the browser locale and
  remembers the choice. Adding a language is a JSON file plus two list entries
  (`frontend/README.md`).
- Web UI connection modal: after "Connect" the UI polls the device and shows
  connecting / connected / failed with a retry, instead of failing silently.
- `frontend/src/lib.ts` exports the UI's API client, i18n, stores and
  components so an application can build a customised UI on top of the
  library's without forking it (git submodule + Vite alias; see
  `frontend/README.md`). A `registerTranslations()` hook lets that
  application add its own translated namespaces.
- `tools/test_server.py --auth USER:PASS` fakes Basic Auth.
- Host test for URI percent-decoding (`test/uri_decode/run.sh`).

### Changed

- Embedded Web UI grows from ~10 KB to ~16 KB gzipped (nanostores runtime plus
  four translation catalogs). Size claims updated across the docs.
- Regenerated `src/arduino/webui_assets.h` for the new UI.
- `benchmark_firmware/` is ignored like `test_harness/` (nested repo).

### Fixed

- `DELETE /networks/:ssid`, `PUT /vars/:key` and `DELETE /vars/:key` now
  percent-decode the path segment. SSIDs or keys containing spaces or other
  reserved characters could previously never be addressed from the Web UI,
  which URL-encodes them. Malformed encodings and values that would overflow
  the target buffer return 400 instead of being silently mangled; `+` is left
  as-is (path segments are not form-encoded). A 32-byte SSID can now be deleted.
- 401 responses carry `WWW-Authenticate: Basic realm="ESP WiFi Config"`, so
  browsers prompt for credentials and the embedded Web UI works with
  `enable_auth = true`. Preflight `OPTIONS` stays unauthenticated.
- Custom Web UI docs: the library does not mount the filesystem (the
  application does), there is no embedded fallback when
  `WIFI_CFG_WEBUI_CUSTOM_PATH` is set, and any file under the custom path is
  served, not just the three fixed assets.

## [0.3.1~1] — 2026-09-12 - ESP Component Registry packaging revision

### Fixed

- Include the embedded web UI assets in ESP Component Registry archives. The
  registry's default `dist` exclusion omitted these files, preventing ESP-IDF
  builds with the bundled web UI. GitHub and PlatformIO packages include them
  and remain at 0.3.1; this IDF-only packaging revision changes no library code.

## [0.3.1] — 2026-09-12 - Native Arduino and optional NimBLE-Arduino support

### Added

- Optional NimBLE-Arduino 2.5.1 transport for native Arduino Espressif provisioning
  and Improv BLE, selected with `WIFI_CFG_ARDUINO_NIMBLE=1`. Existing security
  handshakes and wire protocols are retained. Includes examples, CI builds and
  a hardware probe comparing heap, firmware size and restart behavior.
- Native Arduino-ESP32 3.3.11 builds for Arduino IDE/CLI and PlatformIO, with
  `library.properties`, a C++ `ESPWiFiConfig` facade, and C/C++ defaults factory.
- Arduino feature flags, checked-in generated web UI assets, examples for all
  provisioning transports, and Arduino/PlatformIO CI builds.

### Fixed

- Arduino secure-provisioning shutdown waits for the core's manager teardown;
  reconnect restarts wait for its final event, avoiding concurrent destruction.
- Shutdown waits for the manager and Improv Serial worker to finish before
  releasing their state, interrupting connection, scan, and backoff waits.
- Classic ESP32 Improv BLE initializes the controller in BLE mode when using
  the stock Arduino SDK, whose default controller configuration is dual-mode.

### Changed

- Arduino initializes and owns its Wi-Fi interfaces; the manager uses Arduino
  mode changes, restores its reconnect setting on shutdown, and preserves the
  shared NVS partition on initialization errors.
- Improv Serial accepts an Arduino `Stream` while retaining the IDF UART backend.
- Provisioning detects the available managed or in-tree API, fixes managed API
  names/types, and rejects security modes or controls absent from that SDK.
  The managed API lacks random BLE addresses, keep-BLE-on, and per-session
  connection-attempt controls; the IDF backend retains those controls.


## [0.2.4] — 2026-09-10 - Internal cleanup and BLE protocol reference

### Changed

- **Consolidated repeated internal code and removed unused paths.** HTTP
  registration and teardown share one route table; NVS blob loading/saving,
  Improv checksums, backoff calculation, CLI registration, and BLE teardown
  reuse common helpers. Unreachable manager-task messages and unused internal
  functions are removed, and Improv buffers are sized to their maximum frames.
  The public C API, provisioning packet formats, and stored NVS layout are
  unchanged.
- **The `with_ble` example now selects Security 1** with its configured
  `abcd1234` proof of possession. Applications can still select Security 2
  with a salt and verifier.
- **Project links now use the `WiFiConfig` GitHub organization and
  `wificonfig.com` documentation domain.**

- **`CONFIG_WIFI_MGR_IMPROV_SERIAL_UART_NUM` and
  `CONFIG_WIFI_MGR_IMPROV_SERIAL_BAUD` are now
  `CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM` and
  `CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD`.** These were the last two Kconfig
  symbols carrying the pre-0.1.0 `WIFI_MGR_` prefix, sitting in a menu whose
  every other entry — including the `WIFI_CFG_ENABLE_IMPROV_SERIAL` they depend
  on — already used `WIFI_CFG_`. All symbols now share one prefix.

  The documentation had already moved: `docs/api/kconfig.md` and
  `docs/provisioning/improv-wifi.md` listed the `WIFI_CFG_` names, which did not
  exist. Because kconfig only *warns* on an unknown symbol and drops the
  assignment, anyone who copied that `sdkconfig.defaults` block got a clean
  build that configured nothing and silently fell back to UART0 at 115200. Those
  pages are now correct rather than aspirational.

  No deprecation alias: an existing `sdkconfig` or `sdkconfig.defaults` setting
  the `WIFI_MGR_` names will warn and revert those two settings to their
  defaults. Rename them, or drop them if UART0 at 115200 was what you wanted.

### Fixed

- **Bluedroid Improv BLE advertising starts when provisioning starts.**
  Backend initialization no longer configures advertising data and starts
  advertising early; it now follows the explicit start path, matching NimBLE.
- **The BLE `esp-wifi-config-version` endpoint reports library version
  `0.2.4`.** Its `lib` field previously contained a stale `0.1.0` string even
  when the package manifests identified a newer release.
- **The JSON writer test runner terminates the process it starts on timeout.**
  It previously killed a wrapper shell and could leave a sanitizer probe or
  differential test running. Both probes and the differential test are now
  bounded without orphaning that child process.

### Documentation

- **Integrated the standalone Bluetooth specification into the documentation.**
  The BLE Wire Protocol page consolidates transport, protobuf, security, and
  Python guidance checked against ESP-IDF 5.4.3 and the library source. It
  corrects SSID byte limits, CTR stream handling, SRP byte encodings, and GCM
  nonce guidance; the main BLE reference documents all five JSON endpoints.
- **Clarified provisioning outcomes and timing.** A BLE disconnect after
  credentials are received does not prove Wi-Fi connection success, and the
  separate teardown policy can close BLE before the 15-second reboot backstop.
  Updated related guides and the recorded hardware verification of `network-info`.
- **Expanded the Kconfig reference** to cover missing options and corrected
  its configuration example. The new wire reference is included in navigation
  and the generated AI-readable documentation.

## [0.2.3] — 2026-08-29 - The SoftAP portal can be compiled out

### Added

- **`CONFIG_WIFI_CFG_ENABLE_SOFTAP`, defaulting to `y`.** Turning it off
  compiles out the SoftAP provisioning portal — the access point, the HTTP
  server and its REST API, the eight captive-portal handlers, the portal page
  and the captive DNS responder. It is for devices provisioned exclusively over
  Improv Serial, Improv BLE or Network Provisioning BLE, which until now still
  linked the whole portal and could only suppress it at runtime.

  The default is `y` and is **byte-identical** to 0.2.2 in every configuration
  the benchmark suite builds, so upgrading changes nothing unless the option is
  deliberately set. Measured on an ESP32 with ESP-IDF 5.4.3 at `-Os`, against a
  plain WiFi application:

  | configuration | portal on | portal off | flash saved | heap freed |
  |---|--:|--:|--:|--:|
  | core | +80,512 | +11,672 | **−68,840** | −20,344 |
  | Improv Serial | +85,948 | +22,844 | **−63,104** | −20,348 |
  | Improv BLE | +268,648 | +205,104 | **−63,544** | −20,380 |
  | Network Provisioning BLE | +351,052 | +296,528 | **−54,524** | −20,680 |

  The saving is larger than the portal's own code because dropping the last
  caller of the HTTP server takes `esp_http_server`, `http_parser` and the lwip
  socket paths with it — and, in every build except Network Provisioning BLE,
  cJSON and newlib's floating-point string conversion as well, since the REST
  API was the library's only remaining cJSON caller. Prov-BLE builds keep both,
  because `wifi_provisioning` uses cJSON itself.

  With the option off, `wifi_cfg_start_ap()`, `wifi_cfg_stop_ap()`,
  `wifi_cfg_get_ap_status()`, `wifi_cfg_set_ap_config()`,
  `wifi_cfg_get_ap_config()` and `wifi_cfg_stop_http()` still link and return
  `ESP_ERR_NOT_SUPPORTED`, so application code keeps compiling; `cfg.enable_ap`
  is ignored and logs a warning at init. `CONFIG_WIFI_CFG_ENABLE_WEBUI` now
  depends on this option, as the Web UI is served by the portal's HTTP server.

### Fixed

- **`test/json_writer/run.sh` no longer hangs where AddressSanitizer is
  broken.** On macOS 26 with Apple clang 17 the ASan runtime deadlocks inside
  its own initialiser — dyld allocates while ASan is still installing its
  malloc interceptor — so the test hung before `main()` with no output rather
  than failing. The script now probes the sanitizers by compiling and running
  a trivial program under each, and takes the best that works: address plus
  undefined where possible, undefined alone where ASan is broken, warning on
  stderr when it degrades. `JSON_WRITER_SAN` overrides. Test-only; no library
  code is affected.

## [0.2.2] — 2026-08-24 - Responses stream instead of buffering

### Changed

- **HTTP responses are now sent with chunked transfer encoding.** This is the
  one change here that is visible from outside the device, so it goes first:
  responses no longer carry a `Content-Length`, they carry
  `Transfer-Encoding: chunked`. Browsers, `fetch()`, `curl`, `requests` and
  anything else speaking HTTP/1.1 handle this transparently. A hand-rolled
  client that insists on `Content-Length` will not.

- **The REST API builds its JSON as it sends it, rather than assembling a tree
  and serialising it.** Every response used to construct a `cJSON` node graph
  and then call `cJSON_PrintUnformatted()`, which allocated a second buffer to
  hold the whole document. A twenty-result `GET /scan` cost roughly 6.4 KB of
  peak heap to answer, and an allocation failure under fragmentation surfaced
  as an HTTP 500. Responses are now written through a 256-byte scratch buffer
  on the handler's stack and flushed as it fills, so the peak is the scratch
  buffer and the handler cannot fail the way the old one could — it does not
  allocate.

  The flash saving is a side effect, and a larger one than the heap change.
  Once nothing in the image calls `cJSON_Print*`, `--gc-sections` drops
  `print_number()` and with it the `sscanf("%lg")` round-trip cJSON performs to
  check that a printed `double` reads back — which is what was linking newlib's
  floating-point `scanf`, `mprec` and `gdtoa`. Measured on an ESP32 with
  ESP-IDF 5.4.3 at `-Os`:

  | configuration | delta |
  |---|--:|
  | core (SoftAP, REST, captive DNS, portal) | **−11,656** |
  | + Web UI | −11,628 |
  | + CLI | −11,652 |
  | + Improv Serial | −11,592 |
  | + Improv BLE | −11,700 |
  | + Web UI and Network Provisioning BLE | **+1,728** |

  That last row is a real cost and not a rounding error. ESP-IDF's
  `wifi_provisioning` component calls `cJSON_Print()` itself, so `print_number`
  stays reachable in those builds however this library writes its own output,
  and they pay for the writer without recovering anything. They still get the
  heap improvement, which is why this is unconditional rather than a Kconfig
  option: there is no configuration in which building a tree in order to throw
  it away is the better implementation.

  **Request parsing is unchanged.** cJSON still handles the two endpoints that
  accept a body. Those are the paths untrusted bytes arrive on, and replacing a
  well-fuzzed parser to recover a few more kilobytes is not a trade worth
  making.

- **`GET /vars` snapshots the variable table under the config lock and streams
  without it.** Streaming directly out of the live table would hold the lock
  across socket writes, which would let a stalled HTTP client block the
  manager task. The previous code did not do that and this does not start.

### Fixed

- **The default captive portal reports what it is doing where you can see it.**
  The status message was rendered above the network list, so on a device that
  can see a dozen access points the "Connecting to…" line appeared off the top
  of the screen — exactly when the user most needs it. It now sits directly
  above the SSID and password fields. The **Connect** button also greys out for
  the duration of the attempt, and a bounded poll of `/status` ends that state
  on success, on a refused association, or after a timeout: a button that greys
  out forever is worse than one that never greyed out at all.

### Added

- **`test/json_writer/`** — a host-side differential test that builds the same
  documents through the new writer and through real cJSON and requires
  byte-identical output, under ASan and UBSan, with a deliberately tiny scratch
  buffer so that every token straddles a flush. It covers the response shapes
  the library emits, all seven short escapes plus `\u00xx` and UTF-8
  passthrough, integer edges including `uint32` maximum, empty arrays, a scalar
  following an array, and the error paths. Run it with
  `./test/json_writer/run.sh`.

## [0.2.1] — 2026-08-22 - The SoftAP survives BLE provisioning

### Fixed

- **The SoftAP no longer disappears when BLE provisioning starts.**
  `wifi_cfg_start_provisioning()` raises the SoftAP and then starts ESP-IDF's
  `wifi_prov_mgr`, whose `wifi_prov_mgr_start_provisioning()` calls
  `esp_wifi_set_mode(WIFI_MODE_STA)` unconditionally — "necessary for scanning
  to work" — and takes the AP with it about twelve milliseconds later. The
  manager has no way to know an AP was meant to stay up; this library is the
  only layer that knows both were started, so reconciling is its job. With
  `enable_ap = true` and Network Provisioning both enabled, the captive portal
  simply never appeared, and the library logged the teardown at INFO and
  carried on with a portal DNS server bound to an interface that no longer
  existed.

  IDF forces station-only mode in three places, not one — at start, when
  credentials arrive, and when provisioning stops — so a single re-assert
  after startup would have fixed the reported symptom and left the AP
  disappearing mid-provisioning instead. The library now reconciles on the
  `AP_STOP` it already observes, bounded to three restarts per provisioning
  session, and logs a warning each time saying what took the AP down.

- **A shared HTTP server that runs out of URI slots now says so.** The twenty
  `httpd_register_uri_handler()` calls behind the REST API discarded their
  return value. On a server the library creates this cannot happen — it sizes
  its own — but on one passed in through `config.http.httpd` it happens
  readily: `HTTPD_DEFAULT_CONFIG()` allows eight handlers and these routes need
  about twenty-two. Registration stopped partway with nothing logged, so the
  device answered `/api/wifi/status` and 404'd `/api/wifi/scan`, which reads as
  a library that half works. `wifi_cfg_http_register_api_handlers()` now
  returns `ESP_ERR_NO_MEM` and logs how many routes were lost and why.

### Added

- **`examples/with_shared_httpd`** — the `config.http.httpd` flow as a
  buildable project. It is the only configuration where the application
  touches the network before `wifi_cfg_init()`, which makes three things its
  responsibility: `esp_netif_init()`, a large enough `max_uri_handlers`, and
  `httpd_uri_match_wildcard`. Every other example leaves `.http.httpd` unset,
  so nothing in CI built this path until now.

### Documentation

- The header's `config.http.httpd` field, the HTTP-sharing guide and the
  Kconfig help all now state the requirements above.
- Three code samples cast event payloads to types that do not exist —
  `wifi_got_ip_t` in the Quick Start and the AI integration guide,
  `wifi_var_changed_t` in the custom variables guide. They now use
  `esp_netif_ip_info_t` and `wifi_var_t`, which is what the header documents.
- `esp_wifi_config.h` carried 66 lines of Vietnamese documentation, including
  the field comments an IDE shows on hover. Translated, and the seven event
  names among them corrected — they referred to `WIFI_EVENT_*`, which is
  ESP-IDF's own base, rather than this library's `WIFI_CFG_EVENT_*`.

## [0.2.0] — 2026-08-22 - Events on esp_event, defaults as a value

### Breaking Changes

- **The `esp_bus` dependency is removed; events move to `esp_event`.**
  The library now publishes its events on ESP-IDF's default event loop
  under a new base, `WIFI_CFG_EVENT` — the same loop it already consumed
  `WIFI_EVENT` and `IP_EVENT` from, and which it creates itself in
  `wifi_cfg_init()`. Register with `esp_event_handler_register()`, using
  `ESP_EVENT_ANY_ID` for a catch-all; handlers take the standard
  esp_event signature. Each `WIFI_CFG_EVT_<NAME>` string macro becomes a
  `WIFI_CFG_EVENT_<NAME>` enumerator of the new `wifi_cfg_event_t`.
  `WIFI_EVT()`, `WIFI_REQ()`, `WIFI_MODULE` and every `WIFI_ACTION_*`
  macro were removed — the bus's action surface was a string-dispatch
  shim over the public C API, so call the matching `wifi_cfg_*` function
  directly. See MIGRATION.md.

  To catch events emitted during startup, call
  `esp_event_loop_create_default()` and register before
  `wifi_cfg_init()`; creating the loop twice is harmless.

  Delivery stays asynchronous, so handlers do not run on the WiFi state
  machine's task or on the httpd task. One failure mode is fixed:
  `esp_bus_emit()` enqueued with a zero timeout and all seventeen call
  sites ignored the error, so a full queue dropped events silently. The
  library still posts with a zero timeout — blocking the state machine
  would be worse — but now checks the result and logs a warning naming
  the event.

  Measured on esp32s3 / IDF 5.5.3: **~5.9 KB of flash** saved across
  every example configuration (`basic` 855,120 → 849,232 bytes) and
  about **5.4 KB of heap**, since `esp_bus` ran a 4 KB-stack task and a
  16 × 64-byte queue while `esp_event`'s loop already exists and is
  already paid for. Static RAM is unchanged. The library also drops from
  one third-party dependency to none.

- **Every `wifi_cfg_config_t` initialiser must now start from
  `WIFI_CFG_DEFAULTS`.** The new `WIFI_CFG_DEFAULTS` (a
  designated-initialiser list) and `WIFI_CFG_DEFAULT_CONFIG()` (the same
  thing as a complete struct value) carry every documented default, so
  the defaults exist as a *value* rather than as init-time patching.
  Passing `NULL` to `wifi_cfg_init()` uses them unmodified.
- **`wifi_cfg_init()` no longer patches unset fields, and rejects a
  zero backoff.** It used to rewrite `max_retry_per_network`,
  `retry_interval_ms` and `retry_max_interval_ms` when they were zero.
  Patching is the only way to express "unset" without an initialiser,
  and it works for a scalar whose zero is nonsensical while failing for
  everything else — a `bool` has no spare value, so `auto_reconnect`
  could not be defaulted at all. Zero now means zero;
  `retry_interval_ms == 0` or `retry_max_interval_ms == 0` returns
  `ESP_ERR_INVALID_ARG` (`retry_interval_ms << retry` is the backoff, so
  a zero base retries with no delay), and `max_retry_per_network == 0`
  logs a warning.
- **`wifi_provisioning_mode_t` and `wifi_reconnect_exhausted_action_t`
  renumbered.** Both had a `[DISABLED]` member on zero, so an omitted
  field selected the one value that does nothing. The working value is
  now zero: `WIFI_PROV_ON_FAILURE` (0), `WIFI_PROV_WHEN_UNPROVISIONED`
  (1), `WIFI_PROV_MANUAL` (2), `WIFI_PROV_ALWAYS` (3); and
  `WIFI_ON_RECONNECT_EXHAUSTED_RESTART` (0),
  `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` (1). Source using the
  enumerator names just needs a recompile. Anything that **stored or
  transmitted the numeric value** (NVS blobs, config files, custom
  protocomm/MQTT payloads) must be versioned or migrated. The library's
  own `esp-wifi-config-network-policy` endpoint reports the mode as a
  string, so stock provisioning clients are unaffected.
- **`wifi_cfg_config_t` layout changed.** Source-compatible for
  designated initialisers — which is what every example and doc uses —
  but dependents must be rebuilt against the new header (automatic for
  an IDF component build).
- **`WIFI_CFG_DEFAULT_AP_SSID` / `_PASSWORD` / `_IP` moved to the public
  header.** `WIFI_CFG_DEFAULTS` expands in the caller's translation
  unit, so everything it names has to be reachable from
  `esp_wifi_config.h`. Applications can now compare against them
  instead of retyping the literals.

### Security

- **A ~109-byte HTTP request could reboot the device, and ~409 bytes
  could wedge it until physically reset.** `read_json_body()` bounded
  the request body's *length* but not its JSON *nesting depth*, and
  cJSON parses by recursive descent — two characters buy one level, so
  a body far inside the 2048-byte limit reached depths that overflowed
  the HTTP task's 4 KB stack. Measured on an ESP32-S3 with IDF 5.5.4:
  depth 40 answered normally, depth 50 rebooted, depth 200 stopped the
  device answering on *any* channel. Basic Auth is off by default and
  the provisioning SoftAP is open by default, so this was reachable by
  anyone in radio range of a device being set up. Bodies nested deeper
  than `WIFI_CFG_JSON_MAX_DEPTH` (16) are now refused with `400` before
  cJSON sees them. No evidence was found of anything beyond a crash,
  and no investigation of exploitability beyond that was done.

### Fixed

- **Improv BLE dropped its own scan response when the neighbourhood packed
  flush with the buffer.** An RPC result is `[command][length][payload]` and
  the length is one byte, so `GET_WIFI_NETWORKS` packed up to 255 payload
  bytes — but `send_rpc_result()` assembled it in a 256-byte buffer, which is
  two of header plus room for 254, and silently returned when it did not fit.
  Measured on a bench with thirteen APs: the device scanned, packed and
  checksummed an answer, and the Improv BLE client waited out its whole
  30-second timeout with nothing to show. It is not a random landing either —
  the total is a function of which SSIDs are on the air, so it stays wrong for
  as long as the neighbourhood does, which is why it read as flakiness. The
  buffer is now sized to the format's own ceiling and the guard logs when it
  refuses.

  Alongside it, the packer is now told what the transport can carry, as
  `max_payload` on the internal RPC entry point. This library asks for an ATT
  MTU of 517 and gets it from desktop and phone clients, so on a normal link
  the format's 255-byte ceiling is reached long first — but a client that
  settles on a smaller MTU carries less than a result can express, and a
  response packed past it is clipped to fit by the host stack and arrives
  claiming bytes that never came. NimBLE reads the negotiated value with
  `ble_att_mtu()`; Bluedroid was not tracking it at all and now does.

  Networks past the budget are still dropped and always will be — no MTU
  changes a one-byte length field. `wifi_cfg_scan()` returns strongest-first
  and deduplicates by SSID, so the cut falls on the faintest neighbours.
  Improv Serial is unaffected: it answers one response per network, which
  cannot overflow. Three silent failure paths in the BLE transport now log.

- **Improv Serial's `driver` dependency is now declared unconditionally.**
  `CMakeLists.txt` appended `driver` to `PRIV_REQUIRES` inside an
  `if(CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL)` block, which never reaches
  ESP-IDF's early dependency-resolution pass — so `driver/uart.h` was never on
  the include path. It compiled anyway because `esp_bus` declared
  `REQUIRES driver` publicly and this component depended on `esp_bus`, so the
  include path arrived transitively. Removing `esp_bus` removed the accident
  and every `improv_serial` build broke. The bug is older than the removal;
  it was simply unobservable. Found by the HIL matrix build (all three boards
  × both IDF series) during pre-merge validation. Costs nothing where Improv
  Serial is off — `examples/basic` measures 0xcf550 bytes either way — since
  the linker drops the unreferenced archive.


- **Improv BLE never checked the RPC command checksum.** The Improv
  packet is `[command, length, ...data, checksum]` in both directions,
  and the checksum is the only integrity check the protocol has above
  the link layer. The library appended a correct one to every result —
  its own comment cites the spec requiring it — while the command path
  handed the raw GATT write straight to `wifi_cfg_improv_handle_rpc()`,
  which validates the length field and nothing else. A corrupted
  `SEND_WIFI_SETTINGS` was therefore executed: the mangled SSID and
  passphrase were written to NVS and connected to.
  `improv_ble_frame_valid()` now checks length and checksum in
  `improv_ble_cmd_task()`, which is the one path both NimBLE and
  Bluedroid reach the core through, and a bad frame answers
  `IMPROV_ERROR_INVALID_RPC`. **Note for client authors:** the length
  check is exact, so a frame that omits the trailing checksum byte is
  now rejected rather than accepted with its last payload byte read as
  the checksum. Conforming clients always send it; one that had been
  getting away without it will start seeing `INVALID_RPC`.
- **`esp-wifi-config-network-info` was unreachable over BLE
  provisioning.** It was registered but never created:
  `wifi_prov_mgr_endpoint_register()` attaches a handler to a name,
  `wifi_prov_mgr_endpoint_create()` allocates the GATT characteristic,
  and only four of the five built-in endpoints got the second call. The
  handler was live with nothing able to reach it — including the
  `network-info` command in this repo's own `tools/wifi_ble_cli`.
  Endpoint discovery on a device returned nine characteristic names and
  that one was not among them. Nothing logged, because registering a
  handler succeeds whether or not a characteristic exists to route to
  it; only the create can tell. Both calls now go through checked
  wrappers that log the failure and name the endpoint.
- **The bundled Web UI was compiled out of every build that used it**,
  so `/` returned 404 — and that is where all eight captive-portal
  detection handlers redirect. A device would come up, advertise its
  SoftAP, hijack DNS and return a correct 302 to the OS, which then
  opened the portal and found nothing there.
  `CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH` is a Kconfig `string` with
  `default ""`, so it is *always defined* and the `#ifndef` guarding
  the embedded asset table was always false. CMake reached the opposite
  conclusion — an empty string is falsy there — and embedded the assets
  anyway, so they shipped and nothing could reach them. CMake now
  defines `WIFI_CFG_WEBUI_EMBEDDED` when it populates `EMBED_FILES`,
  and the C guards test that. No Kconfig change, no flash cost, and
  builds that set a real custom path are unaffected.
- **Every HTTP error response tore down the connection.**
  `send_error()` returned `ESP_FAIL` after successfully sending its
  response, and `esp_http_server` closes the socket whenever a handler
  returns non-OK. Any client that collected a few 4xx responses — a Web
  UI polling an endpoint that 404s, say — burned one connection per
  error against a pool of seven. It now returns `ESP_OK`, because the
  response *was* sent.
- **The 8th concurrent connection hung instead of being refused.**
  `wifi_cfg_http_init()` left `lru_purge_enable` at its default of
  false, so once `max_open_sockets` (7) were in use, further
  connections were accepted at the TCP layer and never answered — the
  client waited out its own timeout while the device looked healthy. A
  browser alone opens up to six connections to one origin, so the Web
  UI plus an OS captive-portal probe was already at the limit. LRU
  purging is now enabled.
- **An oversized request body left the connection unusable.**
  `read_json_body()` refused bodies over `WIFI_CFG_HTTP_MAX_CONTENT`
  without reading them, so the unread bytes were parsed as the *next*
  request and the connection was reset — meaning the intended `400`
  reached the client only about half the time, and a keep-alive
  client's following request never did. The body is now drained before
  the refusal.
- **A request body split across TCP segments was truncated.**
  `httpd_req_recv()` returns what a single read produced;
  `read_json_body()` assumed it returned everything. It now loops until
  `content_len` bytes have arrived.
- **`auto_reconnect` now actually defaults to true**, via
  `WIFI_CFG_DEFAULTS`. `wifi_cfg_init()` applied defaults for
  `max_retry_per_network`, `retry_interval_ms` and
  `retry_max_interval_ms` only, and never touched `auto_reconnect` —
  a `bool` has no spare value to mean "unset". Any application that
  zero-initialised its config — the documented "everything omitted takes
  the library default" style — silently got `auto_reconnect == false`,
  and the whole reconnect block at `esp_wifi_config.c` was gated on it.
  Measured on an ESP32-S3: after a post-connect disconnect (beacon
  timeout when the AP goes away) the device emitted one
  `wifi:disconnected` event and never retried — no `wifi:connecting`,
  ever. `auto_reconnect` stays a plain `bool`: start from the macro and
  `.auto_reconnect = false` means false.
- **`wifi_cfg_init(NULL)` finally means "all defaults".** The header
  claimed this for a long time and did not deliver, because the defaults
  did not exist as a value anywhere. `NULL` now copies
  `WIFI_CFG_DEFAULT_CONFIG()` verbatim.
- **Partial `default_ap` configs now get the per-field AP defaults the
  header documents.** `set_default_ap_config()` ran only when there was
  no AP config at all, so supplying `.default_ap = { .ssid = "X" }`
  (or loading a legacy NVS blob) left `ip`, `netmask`, `gateway`,
  `max_connections` and the DHCP range blank. A new
  `normalize_ap_config()` backfills every documented default after the
  AP config is resolved, whichever source it came from. `password` is
  left alone — empty means "open network", a real choice.
- **The auto-reconnect backoff no longer blocks the manager task.** The
  reconnect branch ended in `vTaskDelay(pdMS_TO_TICKS(delay))`, so the
  task that owns the reconnect state machine slept through the entire
  backoff and could not service its own queue — with the default
  5 s → 60 s schedule that is up to a minute of deafness per retry, and
  the queue is 10 deep with `xQueueSend(..., 0)`, so events arriving in
  that window were silently dropped. Measured on an ESP32-S3 with a 30 s
  backoff: the retry fired at 29.99 s regardless of what happened in
  between. The delay is now a *deadline* — the task's existing
  `xQueueReceive()` uses whatever is left of it as its timeout, so the
  backoff is a maximum that a relevant message can cut short. Cancelled
  by `STA_CONNECTED`, `GOT_IP`, a disconnect request, and any call to
  `wifi_cfg_start_connect_sequence()`; deliberately *not* by scan
  completion or soft-AP events, which say nothing about the upstream
  network and would let an HTTP client collapse the backoff into a
  busy-loop. The interval schedule (`retry_interval_ms << retry`, capped
  at `retry_max_interval_ms`) is unchanged. Side effects: an explicit
  `wifi_cfg_connect()` during a backoff is no longer undone by the retry
  that was already scheduled, a `wifi_cfg_disconnect()` during a backoff
  is no longer reversed, and `wifi_cfg_deinit()` no longer has to wait
  out the backoff before the task observes `WM_INT_EVT_STOP`.

### Changed

- **`wifi_cfg_init()` warns when a `[DISABLED]` provisioning enum value
  is selected.** `WIFI_PROV_ALWAYS` and
  `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` still behave as
  `WIFI_PROV_MANUAL` and "retry indefinitely" respectively. They are no
  longer the zero value, so reaching them takes a deliberate choice
  rather than an omission — but the warning stays, because the choice
  does not do what its name suggests. The `on_reconnect_exhausted`
  warning also flags the live side effect: with `enable_ap` set and
  `max_reconnect_attempts > 0`, that value makes `wifi_cfg_stop_http()`
  return `ESP_ERR_INVALID_STATE`.

### Documentation

- Every documented default now lives in one place, `WIFI_CFG_DEFAULTS`,
  so the header's field docs and the values init actually applies can no
  longer drift apart.
- `MIGRATION.md` gained a **0.2.0** section covering the macros, the
  removal of init-time patching, and the enum renumbering (with the
  old→new numeric tables).
- Every example and every documented config sample now starts from
  `WIFI_CFG_DEFAULTS` and shows only its non-default settings.
- Every field of `wifi_cfg_config_t` now states its default (or states
  that it has none) in the header, including the previously silent
  `stop_provisioning_on_connect`, `provisioning_teardown_delay_ms`,
  `http_post_prov_mode`, `always_use_ap_defaults` and `enable_ap`.
- `prov_ble.security2_username` no longer claims a `"wificfg"` default.
  The username never reaches `wifi_prov_mgr` from the device side; the
  field is application metadata and no default is substituted.
- `wifi_cfg_ap_config_t.dhcp_start` / `.dhcp_end` now note that they are
  stored, defaulted and reported over the API but are **not** programmed
  into the AP netif's DHCP server.
- `improv.serial_uart_num` / `.serial_baud_rate` now point at the
  Kconfig options that actually supply their defaults, and note that
  because `0` means "unset", `UART_NUM_0` cannot be selected in
  preference to a non-zero Kconfig value.


## [0.1.0] — 2026-05-31 - ESP-IDF Network Provisioning over BLE

### Breaking Changes

- **Custom BLE GATT service removed.** The hand-rolled JSON-over-GATT
  service (UUID `0xFFE0` / characteristics `0xFFE1`–`0xFFE3`) and the
  `CONFIG_WIFI_CFG_ENABLE_CUSTOM_BLE` Kconfig option are gone. ESP-IDF's
  official `wifi_provisioning` manager (BLE scheme) is now the
  recommended secure BLE provisioning path. See `MIGRATION.md` for the
  protocol-level migration plan and the steps for updating downstream
  client tools.
- **Minimum ESP-IDF bumped to 5.4.** `idf_component.yml`'s
  `idf.version` is now `>=5.4`. Prior versions are not supported.
- **Network Provisioning and Improv BLE are mutually exclusive at
  Kconfig level.** Both want to own the BLE GAP advertising and the
  NimBLE/Bluedroid host. Pick one per firmware build. Improv Serial is
  independent and remains safe alongside Network Provisioning.
- **`wifi_cfg_ble_config_t` removed; `.ble.device_name` moved to
  `.improv.ble_device_name`.** With the custom 0xFFE0 service gone the
  field only applied to the Improv BLE host bootstrap, but its
  top-level placement implied it controlled BLE for Network
  Provisioning too (it never did — `wifi_prov_mgr` owns its own GAP
  name). Move it under `.improv` where it actually applies, alongside
  `.improv.device_name` (which is the post-connect Device-Info RPC
  value, not the GAP advertised name).

### Added

- `esp_wifi_config_prov_ble.c` — wraps `wifi_prov_mgr_*` with the BLE
  scheme, integrates with the library's lifecycle, and registers four
  custom protocomm endpoints (`esp-wifi-config-version`,
  `esp-wifi-config-capabilities`, `esp-wifi-config-vars`,
  `esp-wifi-config-network-policy`).
- `wifi_cfg_prov_config_t` carries the full runtime configuration:
  `device_name`, `security` version, `pop`, `security2_username`,
  Security 2 salt/verifier, `reset_on_failure`, `max_failed_attempts`,
  `firmware_version`, and the rest of the BLE / lifecycle / endpoint
  knobs. Only two Kconfig options remain:
  `WIFI_CFG_ENABLE_NETWORK_PROVISIONING` (gates the code) and
  `WIFI_CFG_NETWORK_PROVISIONING_BLE` (selects the BLE transport).
- ESP-IDF 6.x compatibility shim — uses the in-tree
  `wifi_provisioning` component on 5.4 and the external
  `espressif/network_provisioning` managed component on 6.x via a
  conditional `idf_component.yml` rule.
- `esp-wifi-config-network-info` protocomm endpoint — reports the
  device's current network state (SSID, IP, connection status) to the
  provisioning client.
- **Automatic reboot after successful BLE provisioning** (default on).
  Espressif's `wifi_provisioning` component has no clean way to tear
  down and rebuild the BLE/NimBLE stack in place after credentials are
  delivered, so the library now reboots on whichever happens first:
  the BLE client disconnecting after `WIFI_PROV_EVT_CRED_RECV`, or a
  backstop timer set on `WIFI_PROV_EVT_CRED_SUCCESS` (default 15000 ms,
  tunable via the new `wifi_cfg_prov_config_t.reboot_max_wait_ms`).
  Opt out with `wifi_cfg_prov_config_t.disable_reboot_on_provisioning_success
  = true` if the application handles the BLE/Wi-Fi handoff itself.
  `prov_ble.stop_after_success` is now ignored while reboot-on-success
  is active. See `MIGRATION.md` for migration guidance.

### Changed

- `examples/with_ble` rewritten to demonstrate Network Provisioning.
- `examples/with_ble_deinit` switched to Improv BLE (the host-stack
  handoff pattern doesn't fit `wifi_prov_mgr` cleanly).
- BLE backends (`esp_wifi_config_ble_nimble.c` /
  `esp_wifi_config_ble_bluedroid.c`) slimmed to the Improv host
  bootstrap only — they no longer carry the `0xFFE0` service.
- **`WIFI_PROV_ALWAYS` and `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION`
  disabled.** Both code paths called `wifi_prov_mgr_start_provisioning()`,
  which in turn calls `nimble_port_init()` — a fatal collision when the
  application has already initialised the BLE stack. The enum values
  remain in the public API (existing configs still compile) but the
  underlying provisioning-start is bypassed with a warning log.
  `WIFI_PROV_ALWAYS` now behaves like `WIFI_PROV_MANUAL` at boot;
  `WIFI_ON_RECONNECT_EXHAUSTED_PROVISION` now keeps retrying
  indefinitely (equivalent to `max_reconnect_attempts = 0`). The
  original code is preserved behind `#if 0` for re-enablement once a
  BLE provisioning path that doesn't depend on Espressif's
  `wifi_provisioning` component is in place. See `MIGRATION.md`.

### Fixed

- **BLE provisioning recovers from client disconnects.** Worked around
  an IDF 5.5.3 NimBLE bug where only the first BLE client to connect
  after boot could complete a provisioning session — subsequent
  reconnects accepted at the link layer then timed out at supervision,
  and the wedged state only cleared on a full reboot. The library now
  subscribes to `PROTOCOMM_TRANSPORT_BLE_DISCONNECTED` and tears
  down + re-initialises the provisioning manager whenever a client
  drops before credentials are delivered. Opt out with the new
  `wifi_cfg_prov_config_t.disable_disconnect_restart = true` if you
  prefer to debug the underlying IDF bug or drive teardown yourself.
- **NimBLE flow-control regression handled.** Added error handling for
  the ESP-IDF 5.5.3 NimBLE flow-control regression encountered during
  provisioning sessions.


## [0.0.4] — 2026-04-26 - BLE KConfig Updates

### Changed

- Added dependencies on the necessary NimBLE configuration options being set when using BLE support


## [0.0.3] — 2026-04-25 - BLE Interface Segregation

### Breaking Changes

- **Renamed `WIFI_CFG_ENABLE_BLE` to `WIFI_CFG_ENABLE_CUSTOM_BLE`** — The Kconfig option now explicitly refers to the custom BLE GATT service (UUID 0xFFE0). Update `sdkconfig.defaults` files accordingly.
- **Removed `ble.enable` from `wifi_cfg_ble_config_t`** — BLE interfaces are now enabled entirely at compile time via Kconfig. Remove `.ble.enable = true` from your `wifi_cfg_config_t` initializer. The `.ble.device_name` field remains.
- **Improv BLE no longer selects custom BLE** — Enabling `WIFI_CFG_ENABLE_IMPROV_BLE` no longer implicitly enables `WIFI_CFG_ENABLE_CUSTOM_BLE`. Each BLE interface is independently configurable. The BLE stack is initialized automatically when either is enabled.

### Changed

- Decoupled the custom BLE GATT interface from Improv WiFi BLE at the Kconfig level, allowing each to be enabled independently.


## [0.0.2] — First release as esp_wifi_config

This is the first release since hard-forking from [tuanpmt/esp_wifi_manager](https://github.com/tuanpmt/esp_wifi_manager). It includes a full rename of the library, numerous bug fixes, significant BLE improvements, and new provisioning capabilities. See the [Migration Guide](MIGRATION.md) for upgrading from esp_wifi_manager.

### Breaking Changes

- **Renamed from `esp_wifi_manager` to `esp_wifi_config`.** All public symbols have been renamed:
  - Functions: `wifi_manager_` → `wifi_cfg_`
  - Types: `wifi_mgr_` → `wifi_cfg_` (config struct is now `wifi_cfg_config_t`)
  - Events: `WIFI_MGR_EVT_` → `WIFI_CFG_EVT_`
  - Kconfig: `WIFI_MGR_` → `WIFI_CFG_`
  - Header: `esp_wifi_manager.h` → `esp_wifi_config.h`
- **`wifi_cfg_deinit()` now takes a `bool deinit_wifi` parameter.** Pass `true` for the old behavior (full teardown), or `false` to tear down the manager while keeping WiFi connected — useful after provisioning completes.
- **Built-in mDNS integration removed.** If you need mDNS, initialize it directly in your application after receiving `WIFI_CFG_EVT_GOT_IP`. See the Migration Guide for details.
- **Provisioning booleans replaced with a unified provisioning mode system.** The separate boolean flags for enabling provisioning methods have been consolidated.
- **Several Kconfig options removed** in favor of runtime config struct fields: `AP_SSID`, `AP_PASSWORD`, `AP_IP`, and `BLE_DEVICE_NAME` are now set via `wifi_cfg_config_t` rather than menuconfig.
- **`esp_bus` dependency** has moved from `tuanpmt/esp_bus` to `thorrak/esp_bus`.

### New Features

- **Improv WiFi support.** Full implementation of the [Improv WiFi](https://www.improv-wifi.com/) standard, with both BLE and Serial transports. Includes a new `with_improv` example.
- **NimBLE Bluetooth stack support.** Choose between Bluedroid and NimBLE for BLE provisioning, enabling use on memory-constrained devices.
- **BLE interface at feature parity with SoftAP.** Added `update_network`, `list_vars`, and `del_var` BLE commands, plus missing status fields.
- **BLE response chunking.** Large BLE responses are now automatically chunked, with an increased SSID buffer size for reliability.
- **BLE command queue.** Commands are now processed via a dedicated task and queue rather than inline in the BLE callback, improving stability.
- **BLE service advertisement.** Service UUID 0xFFE0 is now advertised in BLE broadcasts for easier device discovery.
- **Network upsert.** "Add network" commands now update existing entries instead of failing if the network already exists.
- **Continued BLE use after deinitialization.** BLE can remain active after calling `wifi_cfg_deinit(false)`, with a new `with_ble_deinit` example demonstrating the pattern.
- **Pre-request hook and variable validation** for HTTP API endpoints, giving applications more control over provisioning requests.
- **Option to ignore NVS AP config** and always use the default AP settings provided at init time.
- **HTTP handler registration improvements** for provisioning and API management, including proper URI deregistration when using a shared HTTP server.
- **Mock HTTP test server** (`tools/test_server/`) — a Flask-based server that emulates the esp_wifi_config API for frontend development without hardware.

### Bug Fixes

- **Defer `WIFI_STATE_CONNECTED` until `GOT_IP`** — previously the connected state was emitted before an IP address was assigned, causing race conditions in application code.
- **Fix double AP start/stop events** — AP lifecycle events are now emitted exactly once.
- **Fix reconnect logic** — stale disconnect events from previous connections no longer trigger spurious reconnect attempts. Connected SSID is now properly tracked.
- **Hide hidden networks** from WiFi scan results.
- **Fix AP config loading** to properly prioritize provided defaults over stale NVS data.
- **Fix Web UI initialization order** — fallback page registration now happens at the correct time.
- **Fix custom WebUI builds** — embedded files are no longer included when a custom WebUI path is configured.
- **Fix `set_var` callback** — the "variable changed" callback now fires correctly when setting variables programmatically.
- **Fix gzipped asset serving** — file serving logic now correctly prefers gzipped assets.

### Infrastructure & Documentation

- **Documentation site** at [wificonfig.com](https://wificonfig.com) built with Docusaurus, including AI-friendly `llms.txt`.
- **GitHub Actions CI** — automated builds for all examples on every push.
- **ESP Component Registry** publishing via GitHub Actions on release.
- **PlatformIO Library Registry** support with `library.json`.
- **Migration Guide** (`MIGRATION.md`) documenting all breaking changes with find-and-replace instructions.
