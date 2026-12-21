/**
 * @file esp_wifi_config_dns.c
 * @brief Captive Portal DNS Server - redirects all DNS queries to AP IP
 */

#include "esp_wifi_config_priv.h"
#if WIFI_CFG_SOFTAP
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "esp_wifi_config_dns_answer.h"

static const char *TAG = "wifi_cfg_dns";

#define DNS_PORT 53
/*
 * dns_server_task's own stack, deliberately not WIFI_CFG_TASK_STACK_SIZE:
 * that one is sized for the manager task's event callbacks, and raising it
 * used to grow this task too.
 *
 * The task's frame is under 400 bytes, nearly all of it the packet buffer,
 * but more than the frame runs here. recvfrom() frees the received pbuf on
 * this stack, and for a Wi-Fi packet that hands the RX buffer back to the
 * driver (esp_netif_free_rx_buffer), which can log an error through vprintf
 * from down there: about 2.3 KB below the frame. With
 * CONFIG_LWIP_TCPIP_CORE_LOCKING (Arduino's default) sendto() also runs
 * lwIP's UDP output and the driver's TX path here, which is deeper still.
 * Add the coprocessor save area and an interrupt frame, and only 4 KB has
 * a real margin. Lower this only against a high-water mark measured on
 * hardware, not a static estimate.
 */
#define DNS_TASK_STACK 4096

static int dns_sock = -1;
static bool dns_running = false;

/**
 * @brief DNS server task
 */
static void dns_server_task(void *arg)
{
    // One buffer for both directions: the reply is the query plus a 16-byte
    // answer, built in place by wcfg_dns_answer().
    uint8_t buf[WCFG_DNS_BUF_SIZE];
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);

    ESP_LOGD(TAG, "DNS server task started");

    while (dns_running) {
        int len = recvfrom(dns_sock, buf, sizeof(buf), 0,
                          (struct sockaddr *)&client_addr, &addr_len);

        if (len < 0) {
            // EAGAIN (11) is expected on socket timeout - ignore it
            int err = errno;
            if (err != EAGAIN && err != EWOULDBLOCK && dns_running) {
                ESP_LOGW(TAG, "DNS recvfrom error: %d", err);
            }
            continue;
        }

        // Get AP IP address
        uint32_t ap_ip = 0;
        esp_netif_ip_info_t ip_info;
        if (g_wifi_cfg && g_wifi_cfg->ap_netif &&
            esp_netif_get_ip_info(g_wifi_cfg->ap_netif, &ip_info) == ESP_OK) {
            ap_ip = ip_info.ip.addr;
        }

        if (ap_ip == 0) {
            continue;
        }

        // Build response; 0 means a malformed or unsupported query: drop it
        size_t resp_len = wcfg_dns_answer(buf, len, sizeof(buf), ap_ip);
        if (resp_len > 0) {
            sendto(dns_sock, buf, resp_len, 0,
                  (struct sockaddr *)&client_addr, addr_len);
            if (LOG_LOCAL_LEVEL >= ESP_LOG_DEBUG) {
                // The reply is sent: turn its (validated) QNAME into a dotted
                // name, with any byte that is not printable ASCII shown as '?'
                for (size_t i = WCFG_DNS_HEADER_LEN, l; (l = buf[i]) != 0; i += l + 1) {
                    buf[i] = '.';
                    for (size_t j = i + 1; j <= i + l; j++) {
                        if (buf[j] < 0x20 || buf[j] > 0x7E) {
                            buf[j] = '?';
                        }
                    }
                }
                ESP_LOGD(TAG, "DNS query: %s", buf[WCFG_DNS_HEADER_LEN] ?
                         (const char *)&buf[WCFG_DNS_HEADER_LEN + 1] : ".");
            }
        }
    }

    ESP_LOGD(TAG, "DNS server task stopped");
    vTaskDelete(NULL);
}

esp_err_t wifi_cfg_dns_start(void)
{
    if (dns_running) {
        return ESP_OK;
    }

    // Create UDP socket
    dns_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (dns_sock < 0) {
        ESP_LOGE(TAG, "Failed to create socket: %d", errno);
        return ESP_FAIL;
    }

    // Set socket options
    int opt = 1;
    setsockopt(dns_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Set receive timeout
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
    setsockopt(dns_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // Bind to DNS port
    struct sockaddr_in server_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    if (bind(dns_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        ESP_LOGE(TAG, "Failed to bind socket: %d", errno);
        close(dns_sock);
        dns_sock = -1;
        return ESP_FAIL;
    }

    dns_running = true;

    // Create DNS server task
    BaseType_t ret = xTaskCreate(dns_server_task, "dns_srv", DNS_TASK_STACK, NULL, WIFI_CFG_TASK_PRIORITY, NULL);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create DNS task");
        dns_running = false;
        close(dns_sock);
        dns_sock = -1;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "DNS server started on port %d", DNS_PORT);
    return ESP_OK;
}

esp_err_t wifi_cfg_dns_stop(void)
{
    if (!dns_running) {
        return ESP_OK;
    }

    dns_running = false;

    // Close socket to unblock recvfrom
    if (dns_sock >= 0) {
        close(dns_sock);
        dns_sock = -1;
    }

    // Wait for task to finish
    vTaskDelay(pdMS_TO_TICKS(100));

    ESP_LOGI(TAG, "DNS server stopped");
    return ESP_OK;
}

#endif // WIFI_CFG_SOFTAP
