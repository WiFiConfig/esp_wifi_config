#pragma once

// The library's own compile-time log level: menuconfig on IDF, a build flag on
// Arduino/PlatformIO (like the capacity limits). Unset leaves the project's
// level.
//
// This lives in its own private header, not esp_wifi_config_build.h, because
// the public header includes build.h: an override there would also apply to
// every application file that includes esp_wifi_config.h. Every logging
// source includes this one instead, through esp_wifi_config_priv.h or
// directly, before or after esp_log.h. ESP_LOGx only reads LOG_LOCAL_LEVEL
// where it expands, hence the #undef.
#include "esp_wifi_config_build.h"

#ifdef CONFIG_WIFI_CFG_LOG_LEVEL
#undef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL CONFIG_WIFI_CFG_LOG_LEVEL
#endif
