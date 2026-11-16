/**
 * @file esp_wifi_config_redirect_url.h
 * @brief Expands the Improv redirect URL template.
 *
 * Header-only and free of any ESP-IDF dependency so that a host build can
 * include it directly (see test/redirect_url). Kept out of the SRCS list for
 * the same reason as esp_wifi_config_uri.h: CMakeLists.txt explains why adding
 * a translation unit there shifts link order and with it the image.
 */
#ifndef ESP_WIFI_CONFIG_REDIRECT_URL_H
#define ESP_WIFI_CONFIG_REDIRECT_URL_H

#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Build the redirect URL from @p tmpl into @p out, replacing the first
 * "{ip}" with @p ip. Every other byte of @p tmpl is copied literally -- it is
 * never used as a format string.
 *
 * @param tmpl      Template, e.g. "http://{ip}/". NULL or "" means no URL.
 * @param ip        Dotted IPv4 string substituted for "{ip}". NULL is treated
 *                  as "".
 * @param out       Destination; NUL-terminated on success.
 * @param out_size  Size of @p out, including room for the NUL.
 * @return Length of the URL (excluding the NUL), or 0 meaning "send none":
 *         no template, or the result does not fit in @p out_size - 1 bytes.
 *         Nothing is truncated.
 */
static inline size_t wcfg_redirect_url_build(const char *tmpl, const char *ip,
                                             char *out, size_t out_size)
{
    if (!tmpl || !*tmpl) return 0;
    if (!ip) ip = "";

    size_t n = 0;
    const char *tok = strstr(tmpl, "{ip}");
    for (const char *p = tmpl; *p; ) {
        const char *src = p;
        size_t k = 1;
        if (p == tok) {
            src = ip;
            k = strlen(ip);
            p += 4;
        } else {
            p++;
        }
        if (n + k >= out_size) return 0;
        memcpy(out + n, src, k);
        n += k;
    }
    out[n] = '\0';
    return n;
}

#ifdef __cplusplus
}
#endif

#endif /* ESP_WIFI_CONFIG_REDIRECT_URL_H */
