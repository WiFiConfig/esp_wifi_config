# The SoftAP provisioning portal: HTTP server + REST API + the eight
# captive-portal handlers, and the captive DNS responder.
#
# Held in variables and interpolated at their original positions in SRCS below,
# rather than list(APPEND)ed after it, because SRCS order is object order is
# link order — and on Xtensa the linker relaxes call instructions according to
# how far apart it ends up placing things. Appending moved these two files to
# the end of the archive and shifted a handful of calls into and out of range,
# which came out as a 64-byte change in an image that should not have moved at
# all. Same objects, different placement. Keeping the order keeps
# WIFI_CFG_ENABLE_SOFTAP=y byte-identical to the releases before it existed,
# which is the property that makes the default safe to ship.
if(CONFIG_WIFI_CFG_ENABLE_SOFTAP)
    set(WIFI_CFG_SRC_HTTP "src/esp_wifi_config_http.c")
    set(WIFI_CFG_SRC_DNS  "src/esp_wifi_config_dns.c")
else()
    set(WIFI_CFG_SRC_HTTP "")
    set(WIFI_CFG_SRC_DNS  "")
endif()

set(SRCS
    "src/esp_wifi_config_webui.c"
    "src/esp_wifi_config.c"
    "src/esp_wifi_config_network.c"
    # Stays unconditional even with the SoftAP portal off: it also holds the
    # public vars API (wifi_cfg_{set,get,del}_var, used by the CLI and the
    # prov-BLE backend) and wifi_cfg_expand_template(), which the BLE device
    # name uses. Only the access-point half is #if'd out inside the file.
    "src/esp_wifi_config_ap.c"
    "src/esp_wifi_config_event.c"
    "src/esp_wifi_config_nvs.c"
    ${WIFI_CFG_SRC_HTTP}
    "src/esp_wifi_config_json.c"
    ${WIFI_CFG_SRC_DNS}
    "src/esp_wifi_config_improv.c"
    # Improv BLE host shim — stubs out when Improv BLE is disabled.
    "src/esp_wifi_config_ble.c"
    # Network Provisioning backend — stubs out when WIFI_CFG_ENABLE_NETWORK_PROVISIONING is off.
    "src/esp_wifi_config_prov_ble.c"
)

set(PRIV_REQUIRES
    json
    mbedtls
    esp_app_format
    # driver carries driver/uart.h for esp_wifi_config_improv_serial.c. It is
    # unconditional for the same reason bt/protocomm are below: a
    # `list(APPEND PRIV_REQUIRES ...)` guarded on CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL
    # does not reach ESP-IDF's dependency scan, so the include path never
    # arrived. Until 0.2.0 that went unnoticed because esp_bus declared
    # `REQUIRES driver` publicly and this component depended on esp_bus, so
    # driver's includes came in transitively. Removing esp_bus removed the
    # accident, and every improv_serial build stopped compiling.
    driver
    # bt + protocomm + wifi_provisioning are listed unconditionally so
    # ESP-IDF's first-pass dependency scan (which runs before sdkconfig is
    # fully resolved) sees them. The implementation files
    # (esp_wifi_config_prov_ble.c, esp_wifi_config_ble*.c) wrap their
    # bodies in #ifdef CONFIG_WIFI_CFG_*, so when these components are
    # not used they contribute zero symbols and the linker drops the
    # unused archives.
    bt
    protocomm
    wifi_provisioning
    # esp_coex exposes esp_coex_preference_set(), called from the prov-BLE
    # backend to bias arbitration toward BT during the iOS prov-scan window.
    esp_coex
)

set(EMBED_FILES)

# `json` stays in PRIV_REQUIRES unconditionally rather than being dropped when
# the portal is off, for the reason documented above: a guarded PRIV_REQUIRES
# does not reach ESP-IDF's first-pass dependency scan. It costs nothing to leave
# it — with _http.c gone the library has no cJSON caller left (outside the
# prov-BLE backend, which brings its own), so libjson.a contributes zero symbols
# and the linker drops the archive, taking newlib's strtod/mprec/gdtoa with it.

# Web UI. The source file is compiled unconditionally: it carries the
# ESP_ERR_NOT_SUPPORTED stub for wifi_cfg_webui_set_asset_provider() when the
# Web UI is off, so application code keeps linking. Kconfig makes the Web UI
# depend on WIFI_CFG_ENABLE_SOFTAP (it is served by the portal's HTTP server).
#
# Which assets get linked in is the WIFI_CFG_WEBUI_SOURCE choice:
#   EMBEDDED    -- the library's frontend/dist via EMBED_FILES (below)
#   FILESYSTEM  -- nothing embedded; served from WIFI_CFG_WEBUI_CUSTOM_PATH
#   APPLICATION -- nothing embedded; the application registers a provider
set(WIFI_CFG_WEBUI_EMBED_FILES NO)
if(CONFIG_WIFI_CFG_ENABLE_WEBUI)
    if(CONFIG_WIFI_CFG_WEBUI_SOURCE_EMBEDDED)
        set(WIFI_CFG_WEBUI_EMBED_FILES YES)
        list(APPEND EMBED_FILES
            "frontend/dist/index.html"
            "frontend/dist/assets/app.js.gz"
            "frontend/dist/assets/index.css.gz"
        )
    endif()

    # The path string is visible in every mode precisely so these checks can
    # run. A non-empty path used to be what selected the filesystem mode; a
    # config carrying one without the matching choice is a leftover from that.
    if(CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH AND NOT CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM)
        message(FATAL_ERROR
            "esp_wifi_config: CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH is set to "
            "\"${CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH}\" but the Web UI source is not the "
            "filesystem. The source is now the CONFIG_WIFI_CFG_WEBUI_SOURCE choice: "
            "add CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM=y to keep serving from that "
            "path, or drop the path. See MIGRATION.md.")
    endif()
    if(CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM AND NOT CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH)
        message(FATAL_ERROR
            "esp_wifi_config: CONFIG_WIFI_CFG_WEBUI_SOURCE_FILESYSTEM=y needs "
            "CONFIG_WIFI_CFG_WEBUI_CUSTOM_PATH set to the mount point the UI files "
            "live under, e.g. \"/littlefs\".")
    endif()
endif()

# Improv Serial. `driver` is declared unconditionally above -- appending it
# here does not reach the dependency scan.
if(CONFIG_WIFI_CFG_ENABLE_IMPROV_SERIAL)
    list(APPEND SRCS "src/esp_wifi_config_improv_serial.c")
endif()

# BLE host bootstrap — only the source files are conditional on
# Improv BLE. The `bt` dependency is already declared unconditionally
# above so the first-pass component scan sees it.
if(CONFIG_BT_ENABLED AND CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE)
    if(CONFIG_BT_BLUEDROID_ENABLED)
        list(APPEND SRCS "src/esp_wifi_config_ble_bluedroid.c")
    elseif(CONFIG_BT_NIMBLE_ENABLED)
        list(APPEND SRCS "src/esp_wifi_config_ble_nimble.c")
    endif()
    list(APPEND SRCS "src/esp_wifi_config_improv_ble.c")
endif()

# IDF 6.x note: on IDF 6.x the `wifi_provisioning` component is removed
# in favour of the `espressif/network_provisioning` managed component
# declared in idf_component.yml. The compile-time switch in
# esp_wifi_config_prov_ble.c handles the include + symbol rename. The
# always-on PRIV_REQUIRES declaration above will need
# `wifi_provisioning` swapped for `network_provisioning` on 6.x — track
# https://github.com/WiFiConfig/esp_wifi_config/issues for the IDF 6.x
# build path.

idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS
        "include"
    PRIV_INCLUDE_DIRS
        "src"
    REQUIRES
        esp_wifi
        esp_netif
        nvs_flash
        esp_http_server
        esp_event
    PRIV_REQUIRES ${PRIV_REQUIRES}
    EMBED_FILES ${EMBED_FILES}
)

# Tell the C side that the frontend assets arrived via EMBED_FILES, i.e. that
# the _binary_*_start/_end linker symbols exist. Without this define the
# embedded mode falls back to src/arduino/webui_assets.h, the same bytes as a
# C array -- which is how Arduino and PlatformIO builds (no component CMake)
# get the bundled UI.
#
# Whether to embed at all is decided from CONFIG_WIFI_CFG_WEBUI_SOURCE_*, which
# the preprocessor can read directly. Only the *mechanism* needs CMake's word.
if(WIFI_CFG_WEBUI_EMBED_FILES)
    idf_component_get_property(lib ${COMPONENT_NAME} COMPONENT_LIB)
    target_compile_definitions(${lib} PRIVATE WIFI_CFG_WEBUI_EMBED_FILES=1)
endif()

# The library's bounded strncpy() calls copy one byte short of the destination
# into a buffer whose last byte is already zero (a zeroed struct, or a
# terminator written after the call), so they truncate on purpose. At -O2
# (CONFIG_COMPILER_OPTIMIZATION_PERF) GCC can see the source lengths and raises
# -Wstringop-truncation on them anyway, and ESP-IDF's -Werror turned that into
# a failed build. Clang has no such warning, and would warn about the flag.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    idf_component_get_property(lib ${COMPONENT_NAME} COMPONENT_LIB)
    target_compile_options(${lib} PRIVATE -Wno-stringop-truncation)
endif()

# Add CLI support after component registration.
# console include paths are propagated via target_link_libraries.
if(CONFIG_WIFI_CFG_ENABLE_CLI)
    idf_component_get_property(lib ${COMPONENT_NAME} COMPONENT_LIB)
    target_sources(${lib} PRIVATE "src/esp_wifi_config_cli.c")
    idf_component_get_property(console_lib console COMPONENT_LIB)
    target_link_libraries(${lib} PRIVATE ${console_lib})
endif()

# Belt-and-suspenders BLE include/link propagation.
# PRIV_REQUIRES bt (above) handles ESP-IDF's dep graph and final-exe link,
# but some build flows (e.g. PlatformIO's espressif32 platform) don't
# always forward bt's INCLUDE_DIRS onto our compile commands. Explicitly
# linking against bt's COMPONENT_LIB target makes CMake propagate
# INTERFACE_INCLUDE_DIRECTORIES regardless.
if(CONFIG_BT_ENABLED AND
   (CONFIG_WIFI_CFG_ENABLE_IMPROV_BLE OR CONFIG_WIFI_CFG_ENABLE_NETWORK_PROVISIONING))
    idf_component_get_property(lib ${COMPONENT_NAME} COMPONENT_LIB)
    idf_component_get_property(bt_lib bt COMPONENT_LIB)
    if(bt_lib)
        target_link_libraries(${lib} PRIVATE ${bt_lib})
    endif()
endif()
