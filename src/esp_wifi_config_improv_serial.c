/**
 * @file esp_wifi_config_improv_serial.c
 * @brief Improv WiFi Serial transport — framing and port I/O
 *
 * Implements the Improv Serial protocol framing:
 *   Header("IMPROV") + version(1) + type(1) + length(1) + data[length] + checksum(1)
 *
 * Which port carries it (ESP-IDF builds; under Arduino the configured Stream
 * is the port):
 *
 *   - the chip's built-in USB-Serial-JTAG port, while a computer is connected
 *     to it (CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG, on chips that have
 *     one);
 *   - otherwise the configured UART.
 *
 * The choice is made at runtime because the build cannot know the board: one
 * ESP32-S3 binary goes onto boards whose USB connector reaches a USB-to-UART
 * bridge and onto boards whose connector reaches the chip's own USB port.
 * Almost no board wires both, so the port with a computer on it is the one.
 *
 * The port is held only while provisioning is open. The RX task takes it when
 * it starts, re-checks the choice every IMPROV_SERIAL_PORT_CHECK_MS, and lets
 * it go when it exits. A driver this file installed is removed again, and the
 * console is handed back the way it was found.
 *
 * Reference: https://www.improv-wifi.com/serial/
 */

#include "esp_wifi_config_build.h"

// Note: CONFIG_WIFI_CFG_ENABLE_IMPROV is derived from the transport flags inside
// esp_wifi_config_priv.h, but priv.h hasn't been included yet at this point —
// gate on the transport flag directly (which always implies IMPROV).
#if defined(CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL)

#include "esp_wifi_config_improv.h"
#include "esp_wifi_config_priv.h"
#include "esp_log.h"
#ifndef ARDUINO_ARCH_ESP32
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "soc/uart_pins.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdatomic.h>

#if !defined(ARDUINO_ARCH_ESP32) && defined(CONFIG_WIFI_CFG_IMPROV_SERIAL_USB_SERIAL_JTAG)
#define IMPROV_SERIAL_HAS_USJ 1
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#else
#define IMPROV_SERIAL_HAS_USJ 0
#endif

static const char *TAG = "wifi_cfg_improv_ser";

/* Frame overhead: "IMPROV" + version + type + length + checksum. */
#define IMPROV_SERIAL_FRAME_OVERHEAD (IMPROV_SERIAL_HEADER_LEN + 4)
/* The frame's length field is one byte, so this is the hard ceiling on what a
 * frame can carry -- and it is below what the protocol core can build: an RPC
 * packet is [cmd][len][<=255 payload], so its payload must stay under 253 to
 * be expressible here at all. */
#define IMPROV_SERIAL_MAX_DATA  255
#define IMPROV_SERIAL_BUF_SIZE  (IMPROV_SERIAL_FRAME_OVERHEAD + IMPROV_SERIAL_MAX_DATA)
#define IMPROV_SERIAL_RX_BUF    512
#define IMPROV_SERIAL_TASK_STACK 4096
/* How often the RX task asks which port should carry Improv. The question is a
 * read of a flag ESP-IDF's connection monitor keeps current, so asking often
 * costs nothing; it bounds how long Improv stays deaf after a computer appears
 * on the USB port -- after a reset the chip re-enumerates on the host about
 * 650 ms in, which can be after provisioning has already opened. */
#define IMPROV_SERIAL_PORT_CHECK_MS 250
/* Upper bound on letting a frame already handed to a driver reach the wire
 * before that driver is removed. */
#define IMPROV_SERIAL_DRAIN_MS  100
/* Upper bound on queueing one frame for the USB port. See serial_send_packet. */
#define IMPROV_SERIAL_USJ_WRITE_MS 50
/* Holds a whole frame, so a frame is queued in one piece or not at all. */
#define IMPROV_SERIAL_USJ_TX_BUF 512

static bool s_configured = false;
static TaskHandle_t s_rx_task = NULL;
static atomic_bool s_running = false;
static SemaphoreHandle_t s_rx_stopped = NULL;

#ifndef ARDUINO_ARCH_ESP32
typedef enum {
    PORT_NONE = 0,
    PORT_UART,
    PORT_USJ,
} serial_port_t;

static int s_uart_num = -1;
static int s_baud = 0;
/* Guards s_port and the driver behind it. Only the RX task changes s_port, so
 * it reads s_port without the lock; every other task that sends takes it, so a
 * frame is never written into a driver that is being removed. */
static SemaphoreHandle_t s_port_lock = NULL;
static serial_port_t s_port = PORT_NONE;
/* True when this file installed s_port's driver, and so owes its removal. A
 * driver that was already installed belongs to the application: Improv uses it
 * and leaves it, and leaves the console alone too. */
static bool s_port_installed = false;
#endif

// =============================================================================
// Ports (ESP-IDF)
// =============================================================================

#ifndef ARDUINO_ARCH_ESP32

static const char *port_name(serial_port_t port)
{
    switch (port) {
        case PORT_UART: return "UART";
        case PORT_USJ:  return "USB-Serial-JTAG";
        default:        return "no port";
    }
}

static bool uart_is_console(uart_port_t uart_num)
{
#ifdef CONFIG_ESP_CONSOLE_UART
    return uart_num == CONFIG_ESP_CONSOLE_UART_NUM;
#else
    (void)uart_num;
    return false;
#endif
}

static serial_port_t port_wanted(void)
{
#if IMPROV_SERIAL_HAS_USJ
    /* True while the port receives USB start-of-frame packets, i.e. while a
     * host is on the other end -- not merely power: a charger or power bank
     * sends none. ESP-IDF documents this. */
    if (usb_serial_jtag_is_connected()) return PORT_USJ;
#endif
    return PORT_UART;
}

/*
 * Console sharing, for both ports.
 *
 * Without a driver, the console writes straight into the port's FIFO, and a
 * log line written while a frame is going out lands in the middle of it. With
 * the console routed through the driver, a frame is one driver write that a
 * log character cannot split, so log lines fall between frames, and Improv
 * clients (ESP Web Tools among them) skip text between frames. So a driver
 * installed here also takes the console for as long as it exists, and gives it
 * back -- to the driverless path ESP-IDF starts with -- before it is removed.
 *
 * This replaces an instruction to applications to call
 * uart_vfs_dev_use_driver() after wifi_cfg_init(). That only worked while the
 * driver was installed at init and never removed; it is now installed when
 * provisioning opens.
 */

/* Called with s_port_lock held and no port acquired. */
static esp_err_t uart_acquire(void)
{
    if (uart_is_driver_installed(s_uart_num)) {
        s_port_installed = false;
        return ESP_OK;
    }

    uart_config_t uart_config = {
        .baud_rate = s_baud,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    // Documented order is configure, route, then install.
    esp_err_t ret = uart_param_config(s_uart_num, &uart_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART param config failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /*
     * Route the peripheral to pins.
     *
     * Without this the UART is clocked, configured and driven, and its TX
     * signal reaches no pad unless something else happened to have muxed
     * it already. With the console on UART0 something else does —
     * `cpu_start` logs "GPIO 3 and 1 are used as console UART I/O pins" —
     * which is why this omission stayed invisible.
     *
     * It was invisible in the worst possible place: with the console moved
     * off UART0 (CONFIG_ESP_CONSOLE_NONE, or the console on USB-Serial-JTAG
     * or another UART), which gives Improv a port to itself, nothing else
     * configures the pins -- so the transport was mute in exactly that
     * configuration, while logging that it had initialised and started.
     *
     * Only UART0's IOMUX defaults are applied. On several targets the
     * defaults for UART1/UART2 land on the SPI flash bus (ESP32: U1TXD is
     * GPIO10, U1RXD GPIO9), so driving them blind would be worse than
     * doing nothing.
     *
     * The console UART is left alone: startup has already routed it, to
     * custom pins if the console was configured that way, and
     * uart_driver_delete() disables the output of any TX pin that
     * uart_set_pin() set up. Routing the console UART here would leave the
     * console mute from the moment Improv hands the port back.
     */
    if (uart_is_console(s_uart_num)) {
        /* Routed at startup; see above. */
    } else if (s_uart_num == 0) {
        ret = uart_set_pin(s_uart_num, U0TXD_GPIO_NUM, U0RXD_GPIO_NUM,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "UART pin routing failed: %s", esp_err_to_name(ret));
            return ret;
        }
    } else {
        ESP_LOGW(TAG, "UART%d pins are not configured by this component. "
                      "If nothing else has routed them, Improv Serial will "
                      "run and transmit nothing; call uart_set_pin() for "
                      "UART%d before wifi_cfg_init().",
                 s_uart_num, s_uart_num);
    }

    ret = uart_driver_install(s_uart_num, IMPROV_SERIAL_RX_BUF, 0, 0, NULL, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_port_installed = true;

#ifdef CONFIG_ESP_CONSOLE_UART
    if (s_uart_num == CONFIG_ESP_CONSOLE_UART_NUM) {
        uart_vfs_dev_use_driver(s_uart_num);
    }
#endif
    return ESP_OK;
}

/* Called with s_port_lock held. */
static void uart_release(void)
{
    if (!s_port_installed) return;

    /* UART1/UART2 pins are routed by the application (see uart_acquire()),
     * and uart_driver_delete() would disable them, leaving Improv mute the
     * next time provisioning opens. Keep the driver; the next acquire finds
     * it installed and uses it. */
    if (s_uart_num != 0 && !uart_is_console(s_uart_num)) {
        s_port_installed = false;
        return;
    }

    /* The driver has no TX ring (tx_buffer_size 0), so uart_write_bytes()
     * returned once a frame was in the FIFO, not once it was sent. The last
     * one is usually the provisioning result. */
    uart_wait_tx_done(s_uart_num, pdMS_TO_TICKS(IMPROV_SERIAL_DRAIN_MS));
#ifdef CONFIG_ESP_CONSOLE_UART
    if (s_uart_num == CONFIG_ESP_CONSOLE_UART_NUM) {
        uart_vfs_dev_use_nonblocking(s_uart_num);
    }
#endif
    esp_err_t ret = uart_driver_delete(s_uart_num);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "UART driver delete failed: %s", esp_err_to_name(ret));
    }
}

#if IMPROV_SERIAL_HAS_USJ
/* Called with s_port_lock held and no port acquired. */
static esp_err_t usj_acquire(void)
{
    if (usb_serial_jtag_is_driver_installed()) {
        s_port_installed = false;
        return ESP_OK;
    }

    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = IMPROV_SERIAL_USJ_TX_BUF,
        .rx_buffer_size = IMPROV_SERIAL_RX_BUF,
    };
    esp_err_t ret = usb_serial_jtag_driver_install(&cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "USB-Serial-JTAG driver install failed: %s", esp_err_to_name(ret));
        return ret;
    }
    s_port_installed = true;

#ifdef CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
    usb_serial_jtag_vfs_use_driver();
#endif
    return ESP_OK;
}

/* Called with s_port_lock held. */
static void usj_release(void)
{
    if (!s_port_installed) return;

    /* Frames still in the driver's TX ring are freed with it. Bounded,
     * because a host can be connected with nothing reading the port, and
     * then the ring never drains. */
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(IMPROV_SERIAL_DRAIN_MS));
#ifdef CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
    usb_serial_jtag_vfs_use_nonblocking();
#endif
    esp_err_t ret = usb_serial_jtag_driver_uninstall();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "USB-Serial-JTAG driver uninstall failed: %s", esp_err_to_name(ret));
    }
}
#endif /* IMPROV_SERIAL_HAS_USJ */

/*
 * Move Improv to `want`, releasing whatever it holds first. RX task only.
 * PORT_NONE releases without acquiring. If the USB port cannot be taken, the
 * UART is tried, so a failed install does not leave Improv deaf.
 */
static void port_set(serial_port_t want)
{
    serial_port_t was = s_port;

    xSemaphoreTake(s_port_lock, portMAX_DELAY);
    switch (s_port) {
        case PORT_UART: uart_release(); break;
#if IMPROV_SERIAL_HAS_USJ
        case PORT_USJ:  usj_release();  break;
#endif
        default: break;
    }
    s_port = PORT_NONE;
    s_port_installed = false;

    esp_err_t ret = ESP_OK;
#if IMPROV_SERIAL_HAS_USJ
    if (want == PORT_USJ) {
        ret = usj_acquire();
        if (ret == ESP_OK) {
            s_port = PORT_USJ;
        } else {
            want = PORT_UART;
        }
    }
#endif
    if (want == PORT_UART) {
        ret = uart_acquire();
        if (ret == ESP_OK) s_port = PORT_UART;
    }
    xSemaphoreGive(s_port_lock);

    // Logged outside the lock: the console may be on the port just changed.
    if (s_port == PORT_UART) {
        ESP_LOGI(TAG, "Improv Serial on UART%d", s_uart_num);
    } else if (s_port == PORT_USJ) {
        ESP_LOGI(TAG, "Improv Serial on USB-Serial-JTAG");
    } else if (want != PORT_NONE) {
        ESP_LOGE(TAG, "Improv Serial has no port: %s", esp_err_to_name(ret));
    } else if (was != PORT_NONE) {
        ESP_LOGI(TAG, "Improv Serial released %s", port_name(was));
    }
}

/* RX task only. */
static int port_read(uint8_t *byte, TickType_t ticks)
{
    switch (s_port) {
        case PORT_UART:
            return uart_read_bytes(s_uart_num, byte, 1, ticks);
#if IMPROV_SERIAL_HAS_USJ
        case PORT_USJ:
            return usb_serial_jtag_read_bytes(byte, 1, ticks);
#endif
        default:
            vTaskDelay(ticks);
            return 0;
    }
}

#endif /* !ARDUINO_ARCH_ESP32 */

// =============================================================================
// Packet TX
// =============================================================================

/**
 * Build and send an Improv Serial packet on the current port.
 * Format: "IMPROV" + version + type + length + data + checksum
 */
static void serial_send_packet(uint8_t type, const uint8_t *data, size_t len)
{
    if (!s_configured || !s_running) return;

    uint8_t buf[IMPROV_SERIAL_BUF_SIZE];
    size_t offset = 0;

    // Header
    memcpy(buf, IMPROV_SERIAL_HEADER, IMPROV_SERIAL_HEADER_LEN);
    offset += IMPROV_SERIAL_HEADER_LEN;

    // Version
    buf[offset++] = IMPROV_SERIAL_VERSION;

    // Type
    buf[offset++] = type;

    /*
     * Length.
     *
     * This used to clamp: `if (len > 200) len = 200;`. That wrote the clamped
     * length into the frame and copied only that many bytes -- but the RPC
     * packet nested inside still declared its original length, so the client
     * received a frame whose inner header claimed more payload than had been
     * sent. A Wi-Fi scan reaches this immediately: measured 2026-08-17, a
     * bench with eleven neighbouring APs produced a 218-byte RPC packet that
     * arrived as 200 bytes declaring 216, with a neighbour's SSID severed
     * mid-string.
     *
     * Dropping is strictly better than truncating. A missing response is a
     * timeout the caller can see; a malformed one is a parse error that looks
     * like a client bug. The buffer is now sized to the format's own ceiling,
     * so this is reachable only by a packet no frame could have expressed.
     */
    if (len > IMPROV_SERIAL_MAX_DATA) {
        ESP_LOGE(TAG, "refusing to send a %u-byte packet: the frame length "
                      "field is one byte", (unsigned)len);
        return;
    }
    buf[offset++] = (uint8_t)len;

    // Data
    if (len > 0 && data) {
        memcpy(buf + offset, data, len);
        offset += len;
    }

    // Checksum: sum of ALL preceding bytes (header + version + type + length + data)
    buf[offset] = improv_checksum(buf, offset);
    offset++;

#ifdef ARDUINO_ARCH_ESP32
    wifi_cfg_arduino_serial_write(buf, offset);
#else
    xSemaphoreTake(s_port_lock, portMAX_DELAY);
    switch (s_port) {
        case PORT_UART:
            uart_write_bytes(s_uart_num, buf, offset);
            break;
#if IMPROV_SERIAL_HAS_USJ
        case PORT_USJ:
            /* Bounded. "Connected" means a host is sending USB frames, not
             * that a program has the port open; with nothing reading, the TX
             * ring fills and stays full. State changes are sent from the
             * Wi-Fi manager's own path, which must not hang on that. */
            usb_serial_jtag_write_bytes(buf, offset,
                                        pdMS_TO_TICKS(IMPROV_SERIAL_USJ_WRITE_MS));
            break;
#endif
        default:
            break;
    }
    xSemaphoreGive(s_port_lock);
#endif
}

static void serial_send_state(void)
{
    uint8_t state = wifi_cfg_improv_get_state();
    serial_send_packet(IMPROV_SERIAL_TYPE_CURRENT_STATE, &state, 1);
}

static void serial_send_error(void)
{
    uint8_t error = wifi_cfg_improv_get_error();
    serial_send_packet(IMPROV_SERIAL_TYPE_ERROR_STATE, &error, 1);
}

// =============================================================================
// Response callback (from protocol core -> serial TX)
// =============================================================================

static void serial_response_cb(uint8_t type, const uint8_t *data, size_t len)
{
    serial_send_packet(type, data, len);
}

// =============================================================================
// State change callback
// =============================================================================

static void serial_state_change_cb(improv_state_t state, improv_error_t error)
{
    serial_send_state();
    if (error != IMPROV_ERROR_NONE) {
        serial_send_error();
    }
}

// =============================================================================
// Packet RX Parser
// =============================================================================

typedef enum {
    RX_STATE_HEADER,
    RX_STATE_VERSION,
    RX_STATE_TYPE,
    RX_STATE_LENGTH,
    RX_STATE_DATA,
    RX_STATE_CHECKSUM,
} rx_parse_state_t;

static void serial_rx_task(void *param)
{
    uint8_t byte;
    /* RX holds the frame's data field only -- not the header, length or
     * checksum bytes around it -- and that field is described by a one-byte
     * length, so IMPROV_SERIAL_MAX_DATA is exactly what can arrive. */
    uint8_t rx_buf[IMPROV_SERIAL_MAX_DATA];
    rx_parse_state_t parse_state = RX_STATE_HEADER;
    size_t header_idx = 0;
    uint8_t pkt_type = 0;
    uint8_t pkt_len = 0;
    size_t data_idx = 0;
    uint8_t checksum = 0;
#ifndef ARDUINO_ARCH_ESP32
    /* A port that could not be taken is not retried until the wanted port
     * changes, so a persistent failure logs once rather than four times a
     * second. */
    serial_port_t failed = PORT_NONE;
    bool checked = false;
    TickType_t last_check = 0;
#endif

    while (s_running) {
#ifdef ARDUINO_ARCH_ESP32
        int read = wifi_cfg_arduino_serial_read(&byte);
#else
        TickType_t now = xTaskGetTickCount();
        if (!checked || now - last_check >= pdMS_TO_TICKS(IMPROV_SERIAL_PORT_CHECK_MS)) {
            checked = true;
            last_check = now;
            serial_port_t want = port_wanted();
            if (want != s_port && want != failed) {
                port_set(want);
                failed = (s_port == want) ? PORT_NONE : want;
                // A frame cannot continue on another port.
                parse_state = RX_STATE_HEADER;
                header_idx = 0;
            }
        }
        int read = port_read(&byte, pdMS_TO_TICKS(100));
#endif
        if (read <= 0) continue;

        switch (parse_state) {
            case RX_STATE_HEADER:
                if (byte == IMPROV_SERIAL_HEADER[header_idx]) {
                    header_idx++;
                    if (header_idx == IMPROV_SERIAL_HEADER_LEN) {
                        header_idx = 0;
                        // Seed checksum with the header bytes we just matched
                        checksum = improv_checksum((const uint8_t *)IMPROV_SERIAL_HEADER,
                                                   IMPROV_SERIAL_HEADER_LEN);
                        parse_state = RX_STATE_VERSION;
                    }
                } else {
                    header_idx = 0;
                }
                break;

            case RX_STATE_VERSION:
                checksum += byte;
                if (byte != IMPROV_SERIAL_VERSION) {
                    ESP_LOGW(TAG, "Unsupported serial version: %d", byte);
                    parse_state = RX_STATE_HEADER;
                } else {
                    parse_state = RX_STATE_TYPE;
                }
                break;

            case RX_STATE_TYPE:
                pkt_type = byte;
                checksum += byte;
                parse_state = RX_STATE_LENGTH;
                break;

            case RX_STATE_LENGTH:
                pkt_len = byte;
                checksum += byte;
                data_idx = 0;
                /* No "too large" case: pkt_len is a byte and rx_buf holds
                 * IMPROV_SERIAL_MAX_DATA of them, so every length the field
                 * can express fits. */
                if (pkt_len == 0) {
                    parse_state = RX_STATE_CHECKSUM;
                } else {
                    parse_state = RX_STATE_DATA;
                }
                break;

            case RX_STATE_DATA:
                rx_buf[data_idx++] = byte;
                checksum += byte;
                if (data_idx >= pkt_len) {
                    parse_state = RX_STATE_CHECKSUM;
                }
                break;

            case RX_STATE_CHECKSUM:
                if (byte != checksum) {
                    ESP_LOGW(TAG, "Checksum mismatch: got 0x%02x, expected 0x%02x", byte, checksum);
                } else {
                    // Valid packet received
                    switch (pkt_type) {
                        case IMPROV_SERIAL_TYPE_RPC_COMMAND:
                            /* Serial spec: one RPC Response per network,
                             * then one with 0 strings. A single combined
                             * response does not fit this transport's frame.
                             * The frame's length byte bounds the whole RPC
                             * packet, so the payload budget is the two header
                             * bytes under it. Chunked responses never come
                             * near it; passing it anyway keeps the ceiling
                             * stated rather than assumed. */
                            wifi_cfg_improv_handle_rpc(rx_buf, pkt_len,
                                                       serial_response_cb,
                                                       IMPROV_TRANSPORT_SERIAL,
                                                       IMPROV_SERIAL_MAX_DATA - 2);
                            break;

                        case IMPROV_SERIAL_TYPE_CURRENT_STATE:
                            // Request for current state
                            serial_send_state();
                            break;

                        default:
                            ESP_LOGD(TAG, "Ignoring serial packet type 0x%02x", pkt_type);
                            break;
                    }
                }
                parse_state = RX_STATE_HEADER;
                break;
        }
    }

#ifndef ARDUINO_ARCH_ESP32
    port_set(PORT_NONE);
#endif
    xSemaphoreGive(s_rx_stopped);
    vTaskDelete(NULL);
}

// =============================================================================
// Transport API
// =============================================================================

/*
 * Resolves the configuration only. No port is touched until provisioning
 * opens (wifi_cfg_improv_serial_start), so an application that never
 * provisions -- or has finished -- keeps its UART and USB port to itself.
 */
esp_err_t wifi_cfg_improv_serial_init(void)
{
#ifdef ARDUINO_ARCH_ESP32
    if (!wifi_cfg_arduino_serial_ready()) return ESP_ERR_INVALID_STATE;
#else
    int uart_num = CONFIG_WIFI_CFG_IMPROV_SERIAL_UART_NUM;
    int baud = CONFIG_WIFI_CFG_IMPROV_SERIAL_BAUD;

    if (g_wifi_cfg) {
        if (g_wifi_cfg->config.improv.serial_uart_num > 0) {
            uart_num = g_wifi_cfg->config.improv.serial_uart_num;
        }
        if (g_wifi_cfg->config.improv.serial_baud_rate > 0) {
            baud = g_wifi_cfg->config.improv.serial_baud_rate;
        }
    }

    /* Checked here because the driver calls that would reject it now run
     * only when provisioning opens, in a task, where the error is a log line
     * rather than a return value. */
    if (uart_num < 0 || uart_num >= UART_NUM_MAX) {
        ESP_LOGE(TAG, "UART%d does not exist on this chip", uart_num);
        return ESP_ERR_INVALID_ARG;
    }
    s_uart_num = uart_num;
    s_baud = baud;

    if (!s_port_lock) {
        s_port_lock = xSemaphoreCreateMutex();
        if (!s_port_lock) return ESP_ERR_NO_MEM;
    }
#endif

    if (!s_rx_stopped) {
        s_rx_stopped = xSemaphoreCreateBinary();
        if (!s_rx_stopped) return ESP_ERR_NO_MEM;
    }

    // Register state-change callback
    wifi_cfg_improv_register_state_cb(serial_state_change_cb);

    s_configured = true;
    ESP_LOGI(TAG, "Improv Serial initialized");
    return ESP_OK;
}

esp_err_t wifi_cfg_improv_serial_deinit(void)
{
    wifi_cfg_improv_serial_stop();
    s_configured = false;
    if (s_rx_stopped) vSemaphoreDelete(s_rx_stopped);
    s_rx_stopped = NULL;
#ifndef ARDUINO_ARCH_ESP32
    if (s_port_lock) vSemaphoreDelete(s_port_lock);
    s_port_lock = NULL;
    s_uart_num = -1;
#endif
    return ESP_OK;
}

esp_err_t wifi_cfg_improv_serial_start(void)
{
    if (s_running || !s_configured) return ESP_ERR_INVALID_STATE;

    s_running = true;

    BaseType_t ret = xTaskCreate(serial_rx_task, "improv_ser", IMPROV_SERIAL_TASK_STACK,
                                 NULL, 5, &s_rx_task);
    if (ret != pdPASS) {
        s_running = false;
        ESP_LOGE(TAG, "Failed to create serial RX task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Improv Serial started");
    return ESP_OK;
}

/*
 * Returns once the RX task has exited, which is after it has released the
 * port: within one read timeout plus IMPROV_SERIAL_DRAIN_MS.
 */
esp_err_t wifi_cfg_improv_serial_stop(void)
{
    if (!s_running) return ESP_OK;

    s_running = false;

    // Wait for task to exit
    if (s_rx_task) {
        xSemaphoreTake(s_rx_stopped, portMAX_DELAY);
        s_rx_task = NULL;
    }

    ESP_LOGI(TAG, "Improv Serial stopped");
    return ESP_OK;
}

#endif // CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL
