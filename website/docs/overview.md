---
sidebar_position: 0
slug: /
title: Overview
description: ESP WiFi Config — WiFi configuration component for ESP-IDF with multi-network support, auto-reconnect, and provisioning interfaces
---

# ESP WiFi Config

[![Component Registry](https://components.espressif.com/components/thorrak/esp_wifi_config/badge.svg)](https://components.espressif.com/components/thorrak/esp_wifi_config)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

ESP WiFi Config is a WiFi configuration component for ESP-IDF that handles multi-network management, automatic reconnection, and device provisioning through multiple interfaces.

## Features

- **Multi-network support** — Save multiple WiFi networks with priority-based auto-connect
- **Auto-reconnect** — Automatic retry with exponential backoff and failover between saved networks
- **SoftAP mode** — Captive portal for initial configuration (triggers OS popup)
- **Web UI** — Embedded responsive web interface (Preact-based, ~16KB gzipped, five languages)
- **CLI interface** — Serial console commands for configuration
- **Network Provisioning over BLE** — ESP-IDF's official `wifi_prov_mgr` (BLE scheme), driven by Espressif's "ESP BLE Provisioning" mobile apps or `esp_prov`
- **Improv WiFi** — Open standard provisioning via [Web Bluetooth](https://www.improv-wifi.com/) (mutually exclusive with Network Provisioning BLE) or Web Serial (Chrome/Edge)
- **REST API** — HTTP endpoints for remote configuration with CORS support
- **Basic Auth** — Optional authentication for HTTP endpoints
- **Custom variables** — Key-value storage for application settings
- **NVS persistence** — Networks, variables, and AP config stored in flash
- **Event-driven** — Connection, provisioning and config-change events on the default event loop

## Supported Targets

ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C5, ESP32-C6

The ESP32-H2 has no WiFi radio and is not a target for this library.

## Architecture

```
┌──────────────────────────────────────────────────────────────────────┐
│                         ESP_WIFI_CONFIG                              │
│  ┌────────────────────────────────────────────────────────────────┐  │
│  │  WiFi Core                    │  NVS Storage                   │  │
│  │  ─────────                    │  ───────────                   │  │
│  │  • Multi-network              │  • Saved networks              │  │
│  │  • Auto retry + backoff       │  • AP configuration            │  │
│  │  • Reconnect logic            │  • Custom variables            │  │
│  │  • Captive portal + DNS       │                                │  │
│  └────────────────────────────────────────────────────────────────┘  │
│                                                                      │
│  ┌─────────────── Configuration Interfaces ───────────────────────┐  │
│  │                                                                │  │
│  │  ┌────────┐ ┌────────┐ ┌────────┐ ┌────────┐ ┌────────┐        │  │
│  │  │ Web UI │ │  HTTP  │ │  CLI   │ │  BLE   │ │ Improv │        │  │
│  │  │(Preact)│ │  API   │ │(Console│ │  Prov  │ │  WiFi  │        │  │
│  │  └────────┘ └────────┘ └────────┘ └────────┘ └────────┘        │  │
│  │       │          │          │          │          │            │  │
│  │       └──────────┴──────────┴──────────┴──────────┘            │  │
│  │                             │                                  │  │
│  │                             ▼                                  │  │
│  │                 ┌─────────────────────────┐                    │  │
│  │                 │  WiFi Config Core API   │                    │  │
│  │                 └─────────────────────────┘                    │  │
│  └────────────────────────────────────────────────────────────────┘  │
└──────────────────────────────────────────────────────────────────────┘
         │                              ▲
         │ events (WIFI_CFG_EVENT on    │ wifi_cfg_* API calls
         │ the default event loop)      │
         ▼                              │
┌──────────────────────────────────────────────────────────────────────┐
│                           Your application                           │
└──────────────────────────────────────────────────────────────────────┘
```

All configuration interfaces feed into the same core API. Your application handles events (connected, disconnected, got IP, etc.) on ESP-IDF's default event loop under the `WIFI_CFG_EVENT` base — the same way it already handles `WIFI_EVENT` and `IP_EVENT` — rather than polling.

## Dependencies

- **ESP-IDF** >= 5.4
- **cJSON** — JSON parsing (included in ESP-IDF)
- **mbedTLS** — Base64 for Basic Auth (included in ESP-IDF)

## Next Steps

- [Getting Started](./getting-started.md) — Install the component and build your first project
- [AI Integration Guide](./ai-integration-guide.md) — For AI coding assistants: how to integrate this library
- [Provisioning Overview](./provisioning/modes.md) — The provisioning methods (SoftAP, BLE, Improv WiFi) and when they run
- [API Reference](./api/c-api.md) — Full C API documentation
