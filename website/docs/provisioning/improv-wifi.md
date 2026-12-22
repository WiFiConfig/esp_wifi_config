---
sidebar_position: 3
title: Improv WiFi
description: Open-standard provisioning via Web Bluetooth and Web Serial
---

# Improv WiFi

[Improv WiFi](https://www.improv-wifi.com/) is an open standard by ESPHome for provisioning IoT devices over BLE or Serial using web browsers and companion apps.

:::note Mutually exclusive with Network Provisioning BLE
`CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE` and
`CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING` cannot both be enabled in
a single firmware build — they each want to own the BLE GAP advertising
and the NimBLE/Bluedroid host. Pick the protocol that matches your
provisioning client tooling, or ship two firmware variants.

Improv **Serial** (`CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL`) is independent
of BLE and remains safe to enable alongside Network Provisioning BLE.
:::

:::warning ESP-IDF: Improv Serial and the CLI cannot coexist
`CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` depends on
`CONFIG_WIFI_CFG_ENABLE_CLI` being off. Both want to own the console
UART — the CLI prints human-readable output via `esp_console` while
Improv Serial frames binary bytes on the same stream.

If the CLI is enabled, kconfig drops any assignment to
`CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL` **without a warning**: the build
succeeds and ships with no serial provisioning. Check the generated
`sdkconfig` for the symbol rather than assuming your fragment applied.
:::

## Enabling Improv

### Arduino

For native Arduino Improv BLE, put `-DWIFI_CFG_ARDUINO_IMPROV_BLE=1` in the
sketch's `build_opt.h`, or in PlatformIO's `build_flags`. The board package's
stock BLE host is the default. For **NimBLE-Arduino 2.5.1**, install that optional
library and also set `-DWIFI_CFG_ARDUINO_NIMBLE=1`; the `NimBLEImprov` example
includes both flags. See the [Arduino guide](../arduino.md#nimble-arduino) for
setup, RAM measurements and BLE ownership limits.

Improv Serial uses `-DWIFI_CFG_ARDUINO_IMPROV_SERIAL=1` and an
application-supplied `Stream`; see [Arduino serial setup](../arduino.md#ble-and-serial-details).
The two BLE protocols remain mutually exclusive, while Serial can accompany
either one. Arduino builds do not use the Kconfig settings below.

### ESP-IDF Kconfig

```kconfig
# BLE transport (requires Bluetooth enabled)
CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE=y

# Serial transport (optional)
CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL=y
CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM=0
CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD=115200
CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG=y   # default; chips with a built-in USB port
```

#### Which port Improv Serial uses

When provisioning opens, Improv Serial picks one port:

- the chip's built-in USB-Serial-JTAG port, if a computer is connected to it;
- otherwise the UART set by `CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM` (or
  `improv.serial_uart_num`).

"Connected" means the port is receiving USB start-of-frame packets from a
host, so a board powered from a charger or power bank stays on the UART.
Improv re-checks four times a second while provisioning is open and moves to
the other port if the answer changes.

Using the built-in port matters on boards that wire their USB connector only
to it, such as the Seeed XIAO, M5StickC S3 and LilyGO T-Display S3: on a UART
alone, ESP Web Tools can flash them over the cable but cannot provision them.
A board whose connector goes to a USB-to-UART bridge keeps using the UART,
because no computer is on its built-in port.

The built-in port exists on the ESP32-S3, C3, C5 and C6, and Improv uses it
when `CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG` is on (the default).
ESP32 and ESP32-S2 are UART only. Turn the option off if the application uses
the built-in USB port for something else while provisioning is open, or to
keep Improv on the UART on a board with both ports connected to a computer.
With it on, ESP-IDF's USB connection monitor runs a small check every
FreeRTOS tick. That monitor is already present whenever the console uses the
USB port, which on these chips is the ESP-IDF default (as the secondary
console).

Improv holds the port only while provisioning is open. It installs the
port's driver when provisioning opens and removes it when provisioning closes,
or on `wifi_cfg_deinit()`; the rest of the time it leaves the UART and the
USB port alone. If the application has already installed that driver,
Improv uses it as it is, including its baud rate rather than
`CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD`, and leaves it installed.

On UART1 or UART2 the application routes the pins: call `uart_set_pin()`
before `wifi_cfg_init()`. Improv then keeps the driver it installs on that
UART after provisioning closes, because removing the driver would disable
those pins and leave Improv mute the next time provisioning opens.

#### Sharing the port with the console

The ESP-IDF console can stay on the same port. By default it uses UART0,
which is also Improv's default UART, and on chips with a built-in USB port
it also writes to that port as the secondary console. When Improv installs
the driver for a port the console uses, it routes console output through
that driver while it holds it and switches it back when it releases it. Each
Improv frame goes out whole, and log lines fall between frames, where Improv
clients such as ESP Web Tools skip them. Boot and panic messages still bypass
the driver. If the application installed the driver itself, Improv leaves the
console as the application set it.

For a port that carries Improv frames and nothing else, disable the console
(`CONFIG_ESP_CONSOLE_NONE=y`) or move it to a port Improv does not use.

:::note If the link fails with `iram0_0_seg overflowed`
Improv Serial installs the ESP-IDF UART driver, and with default settings
the driver's ring buffer code is placed in IRAM. Most targets have room to
spare, but a classic ESP32 build that already uses Wi-Fi and BLE often has
almost none, and the linker error does not name this library.

1. Set `CONFIG_RINGBUF_PLACE_FUNCTIONS_INTO_FLASH=y`. This moves the non-ISR
   ring buffer functions to flash and is safe in practically every
   application: it only rules out calling them while the flash cache is
   disabled.
2. If that is not enough, `CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y`
   moves the ISR functions too, but it is only safe when
   `CONFIG_UART_ISR_IN_IRAM` is off **and** nothing else calls the ring
   buffer from an IRAM interrupt. Check that before enabling it: ESP-IDF
   writes a cross-reference table into the link map, and this prints every
   `...FromISR` ring buffer function with the objects that call it:

   ```bash
   awk '/^[xv]Ringbuffer[A-Za-z]*FromISR/{p=1;print;next} /^[^ ]/{p=0} p' build/<project>.map
   ```

   The file next to each function name is `libesp_ringbuf.a`, where it is
   defined; the indented files below it are its callers. Each caller's
   interrupt handler must run from flash: for the UART driver that means
   `CONFIG_UART_ISR_IN_IRAM` off, and other drivers in the list have their
   own IRAM-ISR options to check.
:::

### Runtime Config

```c
wifi_cfg_init(&(wifi_cfg_config_t){
    WIFI_CFG_DEFAULTS,
    // provisioning_mode is already WIFI_PROV_ON_FAILURE from the macro.
    .stop_provisioning_on_connect = true,
    .enable_ap = true,
    // Transports selected via Kconfig (CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE / _SERIAL)
    .improv = {
        .firmware_name = "my_project",
        .firmware_version = "1.0.0",
        .device_name = "My Device",
        .on_identify = my_identify_callback,  // Optional: flash LED/make noise on Identify
        .redirect_url = "http://{ip}",        // Optional: link shown after provisioning
    },
});
```

### Redirect URL

When provisioning succeeds, Improv can hand the client a URL, which it shows
as a link to the device. `redirect_url` controls it:

- **NULL (default) or `""`**: no URL is sent. The client shows a plain
  "connected" message. Leave it unset if the firmware runs no web server.
- **Anything else** is sent as-is, with the first `{ip}` replaced by the
  station's IPv4 address: `"http://{ip}"`, `"http://{ip}:8080/setup"`,
  `"http://mydevice.local/"`. There are no other placeholders.

The same URL goes out over BLE and Serial, both in the reply to Send WiFi
Settings and in the serial Request Current State reply once provisioned. If
the URL is too long for the transport's reply (on BLE, what the negotiated
MTU allows), it is left out and a warning is logged, never truncated.

The library stores only the pointer, so the string must stay valid for as long
as Improv can run: a string literal or a static buffer.

:::note Changed in 0.5.0
Earlier versions always sent `http://<ip>`. To keep that, set
`redirect_url = "http://{ip}"`.
:::

## How to Provision

### Via Web Bluetooth (Chrome/Edge)

1. Open [improv-wifi.com](https://www.improv-wifi.com/) in Chrome or Edge
2. Click "Connect device via Bluetooth"
3. Select the device from the browser pairing dialog
4. Enter WiFi credentials — the device connects and, if `redirect_url` is
   set, returns a link to itself

### Via ESPHome Companion App

1. Install the ESPHome app (Android/iOS)
2. The device appears automatically for Improv provisioning
3. Tap and enter WiFi credentials

### Via Web Serial (if enabled)

1. Open [improv-wifi.com](https://www.improv-wifi.com/) in Chrome or Edge
2. Click "Connect device via Serial"
3. Select the serial port and enter WiFi credentials

## Supported RPC Commands

| Command | ID | Description |
|---|---|---|
| Send WiFi Settings | 0x01 | Provide SSID + password, device connects |
| Identify (BLE) | 0x02 | Flash LED / beep (calls `on_identify` callback) |
| Request Current State (Serial) | 0x02 | Returns the current state; once provisioned, also the redirect URL (if set) |
| Get Device Info | 0x03 | Returns firmware name, version, chip, device name |
| Get WiFi Networks | 0x04 | Triggers a WiFi scan and returns results |

Command 0x02 means different things on the two transports, and the library
follows each one's specification. Over serial it is a state poll that flashers
send repeatedly, so it never calls `on_identify`. Improv Serial has no Identify
command.

### Telling which board is which over BLE

The default advertised name is `ESP32-WiFi-{id}` (`PROV_{id}` for ESP-IDF BLE
provisioning). `{id}` is the last three bytes of the base MAC address (the STA
MAC) in uppercase hex, so a board whose MAC is `24:6F:28:A1:B2:C3` advertises
as `ESP32-WiFi-A1B2C3`.

That suffix is how a host matches a BLE advert to the board it has just
flashed. Flashing tools read the base MAC over the serial bootloader, but the
BLE address is not something a host can always compare against: macOS hides
peripheral addresses, and on ESP32 the Bluetooth MAC is offset from the base
MAC anyway. Compare the name suffix against bytes 3–5 of the MAC the flasher
reported. This works as long as you keep `{id}` in any custom name and the
firmware does not override the base MAC with `esp_base_mac_addr_set()`.

### How many networks a scan returns

The two Improv specifications shape this command differently, and the library
follows each transport's own.

**Serial** sends one response per network and then an empty one to mark the
end, so the list is not bounded by anything the protocol imposes.

**BLE** sends a single response holding every network, which the format caps: a
result's length field is one byte, so no response can carry more than 255 bytes
of payload — roughly eleven networks at three strings each. The library asks
for an ATT MTU of 517, so on a typical link that 255-byte ceiling is what you
hit; a client that negotiates a smaller MTU gets a shorter list still, because
the response is also kept inside what one notification can carry. Whichever
bound bites first, the list is cut to fit.

What survives the cut is chosen for you: scan results arrive strongest-first
and are already deduplicated by SSID, so the networks that drop off are the
faintest ones. A device in a crowded band will not show a user every SSID over
BLE, and cannot — but it will show them the nearby ones.

On the ESP32-C5 with ESP-IDF before 5.5, scans made while Improv BLE is
running list only 2.4 GHz networks; see
[ESP32-C5 on ESP-IDF before 5.5](./ble-gatt.md#esp32-c5-on-esp-idf-before-55).

## BLE Stack Requirements

In ESP-IDF, Improv BLE requires `CONFIG_BT_ENABLED=y` and a NimBLE or Bluedroid host
stack. The BLE stack is initialised automatically when Improv BLE is
enabled — the library does not need any other Kconfig opt-in. See the
[with_improv example](https://github.com/WiFiConfig/esp_wifi_config/tree/main/examples/with_improv)
for a complete sdkconfig. Improv needs neither the host's GATT client nor its
pairing support; [Reducing Footprint](../guides/reducing-footprint#ble-host-peripheral-only)
lists the options that leave them out (23 KB with NimBLE, 117 KB with
Bluedroid on the ESP32).

If you need the official ESP-IDF provisioning protocol instead of
Improv (e.g. for use with the Espressif "ESP BLE Provisioning" mobile
apps), see [BLE Provisioning](./ble-gatt.md). The two are mutually
exclusive at compile time.
