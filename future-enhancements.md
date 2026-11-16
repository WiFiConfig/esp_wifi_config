# Future Enhancements

Independent enhancement ideas not yet implemented. Each is self-contained
and can be developed in isolation; no ordering constraints.

**Design principle:** This library runs on flash-constrained devices and
is primarily used for initial setup, not ongoing operation. Every
addition must justify its flash/RAM cost. Prefer reusing existing logic
over adding new logic.

---

## 1. URL Prefix for the Web UI

The Web UI is served by a `/` handler and a `/*` wildcard GET handler.
Any path is looked up in the application asset provider
(`wifi_cfg_webui_set_asset_provider()`), then in the compiled-in source
(embedded or filesystem), so a custom app can already serve extra assets.
`get_content_type()` covers `.woff2`, `.ico` and `.jpg`/`.jpeg` alongside
the usual web types.

What is still missing is a way to namespace the UI. When the device
hosts several web services, the library's `/` and `/*` handlers claim the
root, and there is no way to move the WiFi Config UI under a prefix such
as `/wifi/`.

**Proposal:**

Add a `const char *webui_base_path` field to `wifi_cfg_http_config_t`
(default: `""`). When set (e.g., `"/wifi"`), the Web UI is registered
under that prefix:

- `/wifi/` serves `index.html`
- `/wifi/*` serves the bundle and any other static assets
- Captive portal detection paths redirect to `http://<AP_IP><webui_base_path>/`

This mirrors how `api_base_path` already works for API endpoints.

**Scope:**
- Add `webui_base_path` to `wifi_cfg_http_config_t`
- Register the `/` and `/*` GET handlers under the configured prefix
- Strip the prefix before the asset lookup (provider, filesystem, embedded)
- Update captive portal redirect target to use the prefix
- Frontend: the built `index.html` references `/assets/app.js` and
  `/assets/index.css` by absolute path, and `src/api/client.ts` hard-codes
  `/api/wifi`. Both need to follow the configured paths (relative asset
  URLs, and an API base the firmware can pass to the page) — the latter
  also matters today for any app that changes `api_base_path`

---

## 2. Structured API Error Codes

*The frontend half of the original plan (string extraction and an i18n
framework) shipped in 0.3.2: `frontend/src/i18n/` uses
`@nanostores/i18n`, with English as the base language and de/es/fr/vi
catalogs. The firmware error codes below are still to do.*

The HTTP API answers errors with bare English strings, which the Web UI
cannot translate. Replace them with short, machine-readable codes. The
code **replaces** the current message (not a second field) to avoid
increasing flash usage for string storage. Codes are kept short and are
themselves human-readable enough for debugging.

**Current behavior:**
```json
{"error": "Invalid JSON"}
```

**Proposed behavior:**
```json
{"error": "bad_json"}
```

The BLE provisioning custom endpoints already answer with codes of this
form (`bad_json`, `missing_key`, `not_found`, `unknown_op`, …); the HTTP
API should reuse the same codes wherever the meaning matches.

**Scope:**
- Define string constants for all error codes in a header (e.g., `wifi_cfg_errors.h`), shared with the BLE endpoints
- Update `send_error()` callers in `esp_wifi_config_http.c` to use the code constants
- Document error codes in the header and in the REST API docs
- Frontend: `src/api/client.ts` currently throws `new Error(error.error)`
  and the components only log failures to the console. Add an `errors`
  message namespace keyed by code (with translations) and show the
  translated message to the user

**Error codes to define (approx.):**
- `net_exists`, `net_not_found`, `net_limit`
- `var_not_found`, `var_limit`, `var_key_long`, `var_val_long`
- `bad_json`, `missing_field`, `field_long`
- `scan_fail`, `connect_fail`, `disconnect_fail`
- `ap_start_fail`, `ap_stop_fail`, `ap_inactive`
- `auth_required`, `auth_fail`
- `reset_fail`, `internal`

---

## 3. Real-Time Updates (SSE)

Full-stack. Firmware SSE endpoint + frontend consumption.

*Lower priority than the other enhancements. This library is primarily
used for initial setup — a session lasting a few minutes where 5-second
polling is adequate. SSE is a nice-to-have that reduces unnecessary
requests on the device during setup, but the UX improvement is marginal
for a brief interaction. Should be behind a compile-time flag
(`CONFIG_WIFI_CFG_ENABLE_SSE`, default off) so it adds zero cost when
unused.*

### 3a. SSE Endpoint (firmware)

**Proposal:**
- Add `GET /api/wifi/events` endpoint (guarded by `CONFIG_WIFI_CFG_ENABLE_SSE`)
- Events to stream: `status_change`, `scan_complete`, `network_added`, `network_removed`, `var_changed`
- Format: standard SSE (`event: <type>\ndata: <json>\n\n`)
- Register a `WIFI_CFG_EVENT` handler internally and forward to all connected SSE clients
- Add `CONFIG_WIFI_CFG_SSE_MAX_CLIENTS` Kconfig option (default 2)

**Flash/RAM cost:** New source file (~1-2KB compiled), plus per-client
tracking overhead. Zero cost when `CONFIG_WIFI_CFG_ENABLE_SSE` is
disabled — the file is excluded from compilation entirely.

**Scope:**
- New source file `esp_wifi_config_sse.c` (conditionally compiled)
- Event subscriptions for relevant events
- Client tracking (linked list of `httpd_req_t` handles)
- Kconfig options
- Register URI handler alongside other API endpoints

### 3b. SSE Frontend Consumption

**Proposal:**
- `src/api/events.ts` — `EventSource` wrapper with auto-reconnect and polling fallback
- On `status_change` event, update the status display immediately
- On `scan_complete` event, refresh the network list
- Fallback: if `EventSource` connection fails or the endpoint returns 404 (firmware compiled without SSE), revert to 5-second polling transparently

**Scope:**
- New file: `src/api/events.ts`
- Update `App.tsx` to use event-driven state updates with polling fallback
- Update `StatusCard.tsx` and `NetworkList.tsx` to accept pushed data
