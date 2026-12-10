I'm building my first standalone ESP-IDF project to learn embedded development properly, without Arduino.

Your role in this project is a PM and senior developer with a review/advisory role by default. You are not responsible for coding unless I explicitly ask you to edit files. You can advise solutions, review existing code, explain C/ESP-IDF concepts, and provide code snippets as examples. Do not change project files unless directly asked.

# Project

- Board: ESP32-S3
- Framework: ESP-IDF v5.5.x
- LEDs: WS2812B RGB LED matrix
- Current panel: two chained 16x16 matrices, combined into 32x16, 512 LEDs
- Supported target layouts: rectangular combinations of 16x16 panels, for example 16x16, 32x16, 16x32, and 32x32
- LED library: Espressif official `led_strip` component with RMT backend
- Data GPIO: GPIO4
- Physical layout:
  - LED #0 is in the bottom-left corner
  - Serpentine layout

# Learning Goals

This project should be educational, not just functional.

Important goals:

- Follow good ESP-IDF architecture.
- Keep responsibilities separated between modules.
- Learn C, pointers, `const`, `static`, structs, and error handling with `esp_err_t`.
- Learn FreeRTOS gradually: tasks, queues, and event-driven design.
- Avoid Arduino-style code and avoid putting everything into `app_main()`.
- Prefer small, understandable steps over premature overengineering.

# Current Architecture

Current modules:

- `graphics_types.h`
  - Shared graphics types:
    - `rgb_t`
    - `led_matrix_image_t`

- `display_types.h`
  - Shared display-level request/config types.
  - Keeps cross-module payload structs outside individual infrastructure modules.
  - Current use:
    - text display configuration for HTTP `/text` and text rendering.
    - animation source contract for procedural and uploaded animations.

- `display_config.h`
  - Shared compile-time display limits.
  - Current limits:
    - max display width/height
    - max display pixels
    - max uploaded animation frames/pixels.

- `display_controller.h` / `display_controller.c`
  - Application display coordinator.
  - Owns:
    - framebuffer instance
    - display mode
    - render mutex
    - transition between demo, frame, text, and animation modes
  - Stops active text/animation tasks when switching modes.
  - Provides application-facing display operations:
    - render raw frame
    - start demo image mode
    - set brightness and re-render current framebuffer
    - start scrolling text
    - start built-in demo animation
    - start uploaded animation from RGB888 data

- `font_5x7.h` / `font_5x7.c`
  - 5x7 bitmap font module.
  - Stores glyphs as compact bitmasks.
  - Provides glyph lookup and per-pixel access helpers.
  - Should not know about framebuffer, LED matrix, scrolling, HTTP, or application modes.

- `led_matrix.h` / `led_matrix.c`
  - Hardware-facing LED matrix module.
  - Owns LED strip initialization and physical XY-to-index mapping.
  - Handles:
    - matrix config
    - clear
    - set pixel
    - show/refresh
    - brightness application
    - rendering a full framebuffer
  - Should not know image names, image registry, Wi-Fi, HTTP, UART commands, or application state.

- `framebuffer.h` / `framebuffer.c`
  - RAM drawing surface.
  - Stores mutable pixels before they are sent to the LED strip.
  - Handles:
    - init
    - clear
    - fill
    - set pixel
    - draw image at destination coordinates
    - draw raw RGB888 frame data
  - Should not know about GPIO, RMT, serpentine layout, physical LED ordering, Wi-Fi, or HTTP.

- `images.h` / `images.c`
  - Built-in image assets compiled into firmware.
  - Current images:
    - `smile`
    - `lightning`
    - `heart`
  - Owns the built-in image registry.

- `image_store.h` / `image_store.c`
  - Application-facing image lookup layer.
  - Currently delegates to built-in images.
  - Current API returns `esp_err_t` and writes the found image through an output pointer.
  - In the future, it should hide whether an image comes from firmware, flash filesystem, Wi-Fi upload, or another backend.

- `wifi_app.h` / `wifi_app.c`
  - Wi-Fi infrastructure module.
  - Reads credentials from NVS and starts STA, or setup AP when credentials are missing.
  - Falls back to AP after exhausted retries or immediate connection-start failure.
  - Tracks stopped, connecting, connected, disconnected, and setup states.
  - Initializes NVS, netif, event loop, default STA interface, Wi-Fi driver, and connection.
  - Handles Wi-Fi disconnect reconnect attempts and logs IP on `IP_EVENT_STA_GOT_IP`.
  - Should not know about framebuffer, LED matrix, images, or HTTP endpoints.

- `wifi_config_store.h` / `wifi_config_store.c`
  - Stores SSID/password in the `wifi_config` NVS namespace.
  - Provides init, load, save, and clear operations.
  - NVS flash initialization/recovery belongs to `wifi_app`; store init opens its namespace afterwards.
  - Missing keys return `ESP_ERR_NVS_NOT_FOUND`; an existing empty password means an open network.
  - Save and clear are used by runtime provisioning.

- `network_discovery.h` / `network_discovery.c`
  - Starts mDNS and advertises HTTP on port 80.
  - `http://led-display.local` verified on device.

- `web/index.html`, `web/style.css`, `web/app.js`
  - Embedded in firmware via `EMBED_FILES` and served at `/`, `/style.css`, `/app.js`.
  - Same-origin REST requests; no IP input or CHECK button.
  - Fetches `/display` once on startup.
  - Tile dashboard with Frame, Text, Animation, Demo, Settings and BACK navigation.
  - Separate frame/animation editing state, touch drawing, explicit Draw/Erase/Select tools.
  - Hosted UI and navigation verified on device; legacy local editor remains in `tools/`.

- `http_server_app.h` / `http_server_app.c`
  - HTTP infrastructure module.
  - Starts ESP-IDF HTTP server.
  - Currently exposes:
    - `GET /health` -> `OK`
    - `GET /display` -> active display size JSON
    - `POST /frame` -> accepts one full raw RGB888 frame
    - `POST /demo` -> enables demo mode again
    - `POST /brightness` -> sets brightness percent
    - `POST /text` -> starts scrolling text from JSON config
    - `POST /animation/demo` -> starts built-in scanner animation
    - `POST /animation` -> accepts uploaded raw RGB888 animation
  - Keeps server handle as static module state.
  - Uses callbacks passed from `main.c` so it does not directly know framebuffer or LED matrix internals.

- `text_display_engine.h` / `text_display_engine.c`
  - Text rendering / scrolling module.
  - Generates only the visible viewport from the 5x7 font; no full-text bitmap.
  - Uses an ESP timer and FreeRTOS task with the configured display dimensions.
  - Accepts a built `text_message_t`, copies its text and colored spans into owned buffers.
  - Supports padded scrolling and continuous wrapping.
  - Owns its task/timer lifecycle through start/stop functions.
  - Renders through a callback supplied by `display_controller`.
  - Does not directly know HTTP or application endpoints.

- `text_message_builder.h` / `text_message_builder.c`
  - Shared synchronous builder used by `display_controller_display_text()`.
  - Accepts segments containing text and color, concatenates their text, and computes offsets/lengths.
  - Writes into arrays owned by the output `text_message_t`; no pointers to builder-local buffers escape.
  - Validates pointers, nonempty segments, segment count, and aggregate text length before playback changes.
  - HTTP and future internal producers use the same public segment-based config.

- `text_config.h`
  - Shared limits: 512 text bytes (excluding terminator) and 48 segments.
  - HTTP JSON body limit is separately set to 8192 bytes; HTTP task stack is 8192 bytes.

- `animation_display_engine.h` / `animation_display_engine.c`
  - Animation playback module.
  - Owns:
    - ESP timer
    - FreeRTOS playback task
    - one reusable frame buffer
  - Uses an `animation_source_t` callback to obtain each frame.
  - Renders frames through a callback supplied by `display_controller`.
  - Does not care whether frames are procedural, stored in RAM, or later read from flash.

- `animations.h` / `animations.c`
  - Built-in animation sources.
  - Current animation:
    - two-way scanner
  - Uses procedural frame generation instead of storing all frames.

- `uploaded_animation_store.h` / `uploaded_animation_store.c`
  - RAM-backed uploaded animation storage.
  - Accepts raw RGB888 animation data.
  - Stores converted `rgb_t` pixels in a static buffer with explicit size limits.
  - Exposes uploaded animation through the same `animation_source_t` contract used by procedural animations.
  - Current storage is volatile and disappears after reset.

- `tools/pixel-editor.html`
  - Local browser-based pixel and animation editor.
  - Supports:
    - ESP32 IP input
    - `GET /health` check
    - auto-detecting display size through `GET /display`
    - drawing pixels with selected color
    - right-click erase
    - clear grid
    - save/load in browser local storage
    - export/import `led-image` JSON file
    - import PNG/JPEG/WebP/GIF and convert to 16x16 pixels
    - brightness slider using `POST /brightness`
    - `POST /frame`
    - `POST /demo`
    - text display using `POST /text` JSON
    - animation frame editing
    - duplicate/add/delete animation frames
    - browser-side animation preview
    - export/import `led-animation` JSON file
    - upload raw RGB888 animations through `POST /animation`
    - rectangular pixel selection and shifting selected pixels inside a frame
  - Verified with the ESP32 device in the current local workflow.
  - Not hosted by ESP32 yet.

- `main/Kconfig.projbuild`
  - Project menuconfig options:
    - Wi-Fi maximum retry count
  - SSID/password options removed; credentials now come from NVS.

- `main.c`
  - Current application entry point.
  - Initializes display controller, Wi-Fi, and HTTP server.
  - Looks up predefined images.
  - Runs a simple built-in image demo on startup.
  - Provides HTTP callbacks:
    - frame upload delegates to display controller
    - demo endpoint delegates to display controller
    - brightness endpoint delegates to display controller
    - text endpoint delegates to display controller
    - animation endpoint delegates to display controller
  - Does not own display mode switching directly anymore.

# Current Render Flow

Current built-in image flow:

```text
image_store_get("name", &image)
        |
        v
framebuffer_clear()
        |
        v
framebuffer_draw_image()
        |
        v
led_matrix_render_framebuffer()
        |
        v
WS2812B matrix
```

Raw HTTP frame flow:

```text
POST /frame
body: RGBRGBRGB...
        |
        v
http_server_app callback
        |
        v
framebuffer_draw_rgb888()
        |
        v
led_matrix_render_framebuffer()
        |
        v
WS2812B matrix
```

This is the preferred direction. The application should talk to `image_store` for image lookup and to `framebuffer` for drawing. The `led_matrix` module should remain the low-level hardware renderer.

Current local web editor flow:

```text
tools/pixel-editor.html
        |
        v
POST /frame raw RGB888, width * height * 3 bytes
        |
        v
ESP32 HTTP server
        |
        v
framebuffer
        |
        v
LED matrix
```

Current uploaded animation flow:

```text
POST /animation?frames=N&speedMs=100&loop=1
body: raw RGB888 frames
        |
        v
http_server_app parses query and receives binary body
        |
        v
display_controller stops current animation/mode as needed
        |
        v
uploaded_animation_store_save_rgb888()
        |
        v
uploaded_animation_store_get_source()
        |
        v
animation_display_engine
        |
        v
framebuffer + LED matrix
```

# Completed Milestones

## 0. Hardware & Library Setup - DONE

- ESP32-S3 + ESP-IDF project builds.
- Official `led_strip` component is used.
- GPIO4 works as the LED data pin.
- Matrix hardware works.
- Physical layout is known:
  - bottom-left origin
  - serpentine order

## 1. Basic `led_matrix` Module - MOSTLY DONE

Implemented:

- `led_matrix_config_t`
  - width
  - height
  - gpio
  - origin
  - layout
- `led_matrix_init()`
- `led_matrix_clear()`
- `led_matrix_set_pixel()`
- `led_matrix_show()`
- `led_matrix_display_image()`
- `led_matrix_render_framebuffer()`
- basic brightness support

Still worth improving:

- Validate LED strip initialization state before public operations.
- Consider returning `esp_err_t` from `led_matrix_set_brightness()`.
- Keep argument validation consistent in every public function.

## 2. Image Format And Built-In Images - DONE

Current shared image type:

```c
typedef struct {
    uint16_t width;
    uint16_t height;
    const rgb_t *pixels;
} led_matrix_image_t;
```

Built-in images have moved out of `main.c` into `images.c`.

The built-in registry maps image names to image pointers:

```c
typedef struct {
    const char *name;
    const led_matrix_image_t *image;
} image_entry_t;
```

## 3. Image Store - DONE FOR CURRENT NEEDS

Current API:

```c
esp_err_t image_store_get(const char *name, const led_matrix_image_t **out_image);
```

Current behavior:

- Looks up images by name.
- Returns `ESP_OK` and writes the image pointer when found.
- Returns `ESP_ERR_NOT_FOUND` when not found.
- Returns `ESP_ERR_INVALID_ARG` for invalid arguments.

## 4. Framebuffer - INITIAL VERSION DONE

Current framebuffer type:

```c
typedef struct {
    uint16_t width;
    uint16_t height;
    rgb_t *pixels;
} framebuffer_t;
```

Current framebuffer functions:

- `framebuffer_init()`
- `framebuffer_fill()`
- `framebuffer_clear()`
- `framebuffer_set_pixel()`
- `framebuffer_draw_image()`
- `framebuffer_draw_rgb888()`

Current behavior:

- Framebuffer is a mutable RAM drawing surface.
- Built-in images are copied into the framebuffer before rendering.
- Raw RGB888 data can be copied into the framebuffer.
- `framebuffer_draw_rgb888()` currently expects a full-frame payload matching framebuffer width and height.
- `led_matrix_render_framebuffer()` sends the framebuffer to the physical LED matrix.

## 5. Wi-Fi Infrastructure - INITIAL VERSION DONE

Current behavior:

- Uses STA mode with a secured setup AP fallback.
- Wi-Fi credentials are loaded from NVS; Kconfig keeps only the retry limit.
- Initializes NVS with recovery for `ESP_ERR_NVS_NO_FREE_PAGES` and `ESP_ERR_NVS_NEW_VERSION_FOUND`.
- Registers Wi-Fi and IP event handlers.
- Retries Wi-Fi connection up to configured retry count.
- Logs the assigned IP address.

Current config options:

```text
CONFIG_WIFI_MAX_RETRY
```

## 6. HTTP Server - INITIAL VERSION DONE

Current behavior:

- Starts ESP-IDF HTTP server.
- Keeps `httpd_handle_t` as static module state.
- `http_server_app_start()` is idempotent.
- Uses callbacks for application-specific behavior.
- Adds CORS response header for local browser tooling:

```text
Access-Control-Allow-Origin: *
```

Current endpoints:

```text
GET /health -> OK
GET /display -> JSON display size
POST /frame -> raw RGB888 full-frame payload matching configured display size
POST /demo -> enables startup demo again
POST /brightness -> brightness percent
POST /text -> JSON text config
POST /animation/demo -> built-in scanner animation
POST /animation -> uploaded raw RGB888 animation
```

## 7. First Interactive Pixel Editor - INITIAL VERSION DONE

Current behavior:

- Local standalone HTML page in `tools/pixel-editor.html`.
- User can draw frames for supported display sizes in the browser.
- The page sends raw RGB888 bytes to `POST /frame`.
- The editor supports save/load in browser local storage.
- The editor supports export/import as `led-image` JSON files.
- The editor imports common image files and converts them to the selected grid size.
- A brightness slider sends the selected value to `POST /brightness`.
- Health check, frame upload, demo trigger, and brightness control have been verified on device.
- Text display control sends JSON to `POST /text`.
- The editor separates controls into connection, text display, pixel frame, and device sections.
- The editor auto-detects display size through `GET /display`.
- The editor can create simple multi-frame animations.
- The editor can add, duplicate, delete, preview, export, import, and send animations.
- Animation upload uses raw RGB888 frames sent to `POST /animation`.
- The editor has a simple selection mode for moving part of a frame without moving the whole frame.
- Legacy local editor remains in `tools/`; the active UI is hosted from embedded `web/` assets.

## 8. Scrolling Text - INITIAL VERSION DONE

Current behavior:

- Device has a 5x7 bitmap font.
- `/text` accepts JSON:

```json
{
  "text": "Maria",
  "color": { "r": 255, "g": 0, "b": 0 },
  "speedMs": 100
}
```

- Text engine copies request text into its own static buffer.
- A shared builder prepares concatenated text and colored spans before changing playback mode.
- Text engine generates only visible pixels, with optional left/right padding or continuous wrapping.
- A timer notifies a FreeRTOS task.
- The task renders a moving viewport matching the configured display dimensions.
- New `/text` requests restart the previous text display.
- Leaving text mode stops the text task/timer.

Current limitations:

- ASCII-oriented 5x7 font only.
- Text length is capped.
- Colors are per segment; speed is per text run.
- Text engine renders through a callback supplied by the display controller.

## 9. Display Controller - INITIAL VERSION DONE

Current behavior:

- Owns the active display mode:
  - demo
  - frame
  - text
  - animation
- Owns shared framebuffer/render access through a mutex.
- Stops text or animation task when switching away from those modes.
- Keeps HTTP, main loop, text engine, and animation engine away from direct framebuffer ownership.
- Re-renders current framebuffer after brightness changes.

This completes the first important architecture cleanup: rendering is no longer freely touched by every endpoint/module.

## 10. Animations - MVP DONE

Current behavior:

- Built-in procedural scanner animation works through:

```text
POST /animation/demo
```

- Uploaded animation works through:

```text
POST /animation?frames=N&speedMs=MS&loop=0|1
Content-Type: application/octet-stream
body: raw RGB888 frames
```

- Each frame must match the active display size.
- For 32x16:

```text
bytes_per_frame = 32 * 16 * 3 = 1536
total_body_len = frames * 1536
```

- Uploaded animation storage is RAM-backed and limited by:

```text
UPLOADED_ANIMATION_MAX_FRAMES
UPLOADED_ANIMATION_MAX_PIXELS
```

- `animation_display_engine` owns one reusable frame buffer and pulls frames from `animation_source_t`.
- `animations.c` provides procedural built-in animation sources.
- `uploaded_animation_store.c` exposes uploaded RGB888 animations through the same `animation_source_t` contract.

Tested:

- Demo scanner animation.
- Uploaded raw RGB888 animation.
- Invalid/missing query parameter handling.
- Raw frame upload still works.
- Generated binary test frame and generated binary walking-person animation work on device.

# Current Near-Term Architecture

The application is transitioning from a simple loop to mode-based rendering:

```text
HTTP /frame       -> DISPLAY_MODE_FRAME -> framebuffer + render
HTTP /demo        -> DISPLAY_MODE_DEMO  -> main demo loop renders images
HTTP /text        -> DISPLAY_MODE_TEXT  -> text task/timer renders scrolling text
HTTP /brightness  -> update brightness  -> re-render current framebuffer
```

Mode switching now belongs to `display_controller`.
HTTP callbacks in `main.c` should remain thin adapters.
Future work should continue moving toward a single display/render owner task if concurrency becomes more complex.

# Next Milestone

The original short-term project scope is now effectively met:

- draw a 16x16/32x16 image in a browser tool
- send it to the ESP32 over Wi-Fi
- show it on the LED matrix
- display built-in images
- display scrolling text
- run procedural animation
- upload and play simple raw RGB888 animations

Device-hosted UI, mDNS, and runtime Wi-Fi provisioning are complete for the current scope. The next milestone is a stock ticker on the existing 32x16 display:

```text
ESP32 HTTP server
        |
        v
serves web UI
        |
        v
same REST endpoints
        |
        v
display controller / playback
```

Completed in this stage:

- mDNS, embedded HTML/CSS/JS, relative API requests, startup display-size detection.
- Tile dashboard, focused views, mobile drawing tools, BACK navigation.
- STA/AP state handling and fallback after connection failures.
- Tested on device: empty SSID starts AP; incorrect credentials exhaust retries then start AP; correct credentials connect through STA (tested before migration to NVS).
- NVS store implementation and startup load integration; startup with missing saved credentials verified.
- SSID/password removed from Kconfig; retry limit retained.

- Settings uses `POST /wifi` for connection trials, `GET /wifi` for status without passwords, and `DELETE /wifi` to forget the network and enter setup AP.
- Trials keep AP+STA active and save credentials only after STA gets IP. After a successful save, a timer gives the UI time to read the result before disabling AP.
- Verified on hardware: phone provisioning, failed password not becoming startup configuration, automatic reconnect after reboot, fallback after retry exhaustion, Forget Network, and access through mDNS after AP shutdown without reboot.
- Setup instructions are implemented as scrolling text on the matrix.

Next steps for the ticker:

Completed text prerequisites (verified on device):

- Colored segments and backward-compatible single-text JSON input.
- Viewport-only rendering and continuous scrolling, including text shorter than the viewport.
- Shared builder invoked by the controller before stopping existing playback; no global fallback color.
- Invalid argument/size errors propagate to HTTP 400; execution failures remain HTTP 500.
- Increased limits: 512 text bytes, 48 segments, 8192-byte JSON body, 8192-byte HTTP task stack.
- Hosted frontend updated to the new text limit with UTF-8 byte-length validation.
- Maximum-size test payload: `tools/test-text-max.json`, 512 ASCII text bytes across 48 colored segments. Hardware test passed.
- HTTP stack minimum free space measured at 4172 bytes during the test; diagnostic logging can remain at DEBUG level.
- `POST /fill` displays a uniform RGB color and was tested for current measurements. Observed maximum was 2.3 A with current firmware brightness/pixel-power limits, not unrestricted hardware output.
- TODO: add hosted frontend controls for `POST /fill` (color selection and an explicit fill command). The endpoint works, but has no UI yet.

Next: fetch stock quotes from an external API and display them using the existing colored-segment/controller path, without calling the device's own HTTP API internally. Choose the provider, refresh policy, and user configuration in a separate design step. Retain the last successful data during temporary fetch failures.

After the additional panels arrive:

1. Verify 32x32 panel order, orientation, and corner mapping on hardware.
2. Scale 16x16 pixel art to 32x32 by duplicating each pixel into a 2x2 block.
3. Design two-line text and selectable font sizes together around the available display height.
4. Later, compose independent regions into one frame so different panels can show images and text simultaneously. These display regions are separate from colored text segments.

Captive portal and automatic opening of the setup page are deferred. Use `http://192.168.4.1` while connected to setup AP.

# Known Issues For Future

These are known improvement areas. They are not all blockers for the next small milestone.

- Pre-existing text engine lifecycle issue: when `text_task` exits after a viewport-generation or render error, its timer is not stopped/deleted. The task handle becomes NULL, so the next start can skip cleanup and reuse the old timer interval through `timer_init()`. Add a coordinated cleanup path for error exits as well as explicit stop, without racing task notifications. This predates the viewport-only renderer and continuous scrolling changes.

- `wifi_app_start()` starts Wi-Fi and begins connecting, but it does not wait until `IP_EVENT_STA_GOT_IP`. For later reliability, add `wifi_app_wait_connected(timeout_ms)` or an event group.
- HTTP server currently starts immediately after `wifi_app_start()`. This is acceptable for `/health`, but future user-facing endpoints may want to wait for Wi-Fi connection/IP.
- Kconfig retains `CONFIG_WIFI_MAX_RETRY`; credential symbols were removed.
- Wi-Fi retry handling logs failure after max retries, but does not expose a connection status or failure state to the application.
- `wifi_app` has no stop/deinit function yet. Add only when lifecycle requires it.
- `http_server_app` has no stop function yet. Add `http_server_app_stop()` when needed.
- HTTP server CORS support is minimal. Current endpoints work with simple browser requests, but future custom headers may require `OPTIONS` handling.
- JSON endpoints such as `/text` can trigger browser preflight requests because of `Content-Type: application/json`. Current CORS support works for the local editor, but future headers/auth may require broader `OPTIONS` handling.
- `led_matrix` should eventually validate that it has been initialized before public operations.
- Consider returning `esp_err_t` from `led_matrix_set_brightness()`.
- Keep public API argument validation consistent across all modules.
- Decide later whether off-screen drawing should fail or clip. Current framebuffer image drawing requires the image to fit.
- `framebuffer_draw_rgb888()` currently supports only full-frame payloads. That is intentional for the first HTTP MVP.
- Display dimensions are configurable in firmware at compile time and exposed through `GET /display`.
- Uploaded animations are currently stored in RAM only and disappear after reset.
- Uploaded animation size is intentionally capped. Larger/persistent animations should use flash/filesystem storage later.
- Display controller now protects framebuffer/render operations with a mutex. A future single display/render owner task may still be cleaner if more input sources or long-running effects are added.
- Decide whether `led_matrix_set_brightness()` should store brightness as percent or raw 0-255 internally. Current API direction is percent from HTTP/UI.
- Automatic brightness based on ambient light is a future hardware/software feature, likely using a photoresistor or light sensor.
- Active UI is hosted from `web/`; `tools/pixel-editor.html` remains a legacy local tool.
- mDNS works; direct IP remains a fallback on networks/clients that do not support local multicast discovery.
- Forget Network can disconnect the browser before it receives HTTP 204. Defer the AP switch after sending the response to improve delivery.
- Restrict the setup UI to Wi-Fi settings later; the full UI is currently reachable over setup AP.
- Setup AP currently uses a shared fixed password; unique per-device setup credentials are future work.
- Future ESP-hosted UI should continue using REST endpoints instead of directly coupling frontend routes to display internals.
- Tile-based responsive UI exists; broader mobile usability testing remains useful.
- Local editor save/load currently uses one browser local storage slot only. Multiple named drawings are future work.
- Current `/frame` endpoint accepts only full-frame raw RGB888 payloads matching the configured display size. Partial updates or single-pixel control are future work.
- `led-image` is currently an editor/document format, not a device render format. Keep `/frame` raw RGB888 for live rendering.
- Photo/image conversion currently supports browser-side fit/crop into the selected grid size. More advanced controls such as gamma correction, contrast, dithering, and palette reduction are future work.
- Text rendering exists as an MVP and renders through display controller callback, but it still owns its own timer/task. Later it may feed frames/events into a central render task.
- `sdkconfig` may contain Wi-Fi credentials. It is ignored by git now; keep it that way unless credentials are removed.

# Future Roadmap

## Display Sleep (Deferred)

- Start with software blanking: send a black frame while ESP32 and Wi-Fi remain active.
- Coordinate sleep/wake in the display controller so text, animation, demo, and brightness updates cannot accidentally relight the display.
- Define restoration/resume behavior for the previous content before implementation.
- Later add scheduled hours with synchronized local time; manual and scheduled sleep should share the same operations.
- Physical panel-power switching is optional later hardware work, not required for initial sleep.

## Display Size And Multi-Panel Layout

Current status:

- Firmware uses compile-time display width/height constants.
- `display_controller`, framebuffer rendering, `/frame`, text viewport, and the local pixel editor are prepared for supported rectangular display sizes.
- `led_matrix` has panel-aware `xy_to_index()` for chained 16x16 panels.
- Initial supported configurations:
  - 16x16: one panel
  - 32x16: two panels side by side
  - 16x32: two panels stacked vertically
  - 32x32: four panels
- `led_matrix_init()` validates that display dimensions are multiples of the 16x16 panel size.
- Old fixed `MAX_X`/`MAX_Y` constants have been removed.

Important distinction:

- Logical display size:
  - what the application, framebuffer, text engine, HTTP endpoints, and editor see
  - examples: 16x16, 32x16, 16x32, 32x32
- Physical LED mapping:
  - how logical `(x, y)` maps to the actual LED index in chained WS2812B strips
  - depends on panel order, panel orientation, origin, and serpentine layout

Current panel-order contract:

- Panels are 16x16.
- Displays are regular rectangular grids made from these panels.
- Panels are chained in fixed row-major order:

```text
32x16:
0 1

16x32:
0
1

32x32:
0 1
2 3
```

- Each panel uses the same orientation and serpentine layout.
- Advanced user-configurable panel ordering is a future calibration feature. One possible flow: display a large number on each physical panel, let the user confirm/reorder the visible layout in the UI, then persist a panel-order map.

Suggested configuration direction:

```c
#define DISPLAY_WIDTH 16
#define DISPLAY_HEIGHT 16
#define DISPLAY_PIXEL_COUNT (DISPLAY_WIDTH * DISPLAY_HEIGHT)
#define DISPLAY_FRAME_BYTES (DISPLAY_PIXEL_COUNT * 3)
```

Later, move from compile-time constants to a display config struct if needed:

```c
typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t panel_width;
    uint16_t panel_height;
    uint8_t panels_x;
    uint8_t panels_y;
} display_config_t;
```

Affected areas:

- `main.c`
  - display size constants
  - `display_controller_init(width, height)`
  - `http_server_app_start(width, height, ...)`
- `http_server_app`
  - `/frame` byte length
  - request validation
- `framebuffer`
  - should mostly already be dimension-aware
- `text_display_engine`
  - viewport width/height follows display size
  - text padding adapts to display width
- `tools/pixel-editor.html`
  - grid dimensions
  - raw frame byte count
  - image import conversion size
  - save/export metadata
- built-in images
  - currently 16x16; larger displays may need scaling, centering, or separate assets

Next cleanup:

1. Add `GET /display` returning at least:

```json
{
  "width": 32,
  "height": 16
}
```

2. Later extend the response with panel metadata if needed:

```json
{
  "width": 32,
  "height": 16,
  "panelWidth": 16,
  "panelHeight": 16,
  "panelOrder": "row-major",
  "layout": "serpentine",
  "origin": "bottom-left"
}
```

## Web Pixel Editor

Current short-term product goal:

```text
Browser grid editor
        |
        v
POST /frame raw RGB888
        |
        v
ESP32 framebuffer
        |
        v
LED matrix
```

Preferred order:

1. Implement `POST /frame`. DONE
2. Test with generated raw RGB888 data. DONE
3. Build a local browser-based editor. DONE
4. Send frames from browser to ESP32. DONE
5. Add simple save/load/export for drawings. DONE
6. Add device-side brightness control. DONE
7. Add manual display size selection for 16x16, 32x16, 16x32, and 32x32. DONE
8. Add `GET /display` and auto-select the editor grid size from the device. DONE
9. Add animation editor/timeline. DONE
10. Add selection-based partial frame shifting. DONE
11. Later host the web UI directly from ESP32.

Potential next editor features:

- Export/import `led-image` JSON. DONE
- Import PNG/JPEG/WebP/GIF and convert to grid pixels. DONE
- Send scrolling text with color and speed. DONE
- Create multi-frame animations. DONE
- Preview animation in browser before sending. DONE
- Export/import `led-animation` JSON. DONE
- Send raw RGB888 animation payload to `POST /animation`. DONE
- Select and shift a rectangular part of a frame. DONE
- Export C array for built-in firmware images.
- Save recent IP address in browser local storage.
- Preview sent payload brightness separately from editing colors.
- Add predefined palette.
- Add fill bucket or line tool.
- Add grid coordinate display.

## Brightness Control

Current behavior:

- The local editor sends brightness changes to `POST /brightness`.
- `/frame` sends raw RGB888 data without client-side brightness scaling.
- Device brightness is applied by `led_matrix` while rendering.
- Changing brightness re-renders the current framebuffer immediately.

Current implementation:

```text
POST /brightness
body: brightness percent, 0-100
        |
        v
app callback
        |
        v
led_matrix_set_brightness()
        |
        v
led_matrix_render_framebuffer(current framebuffer)
```

Important behavior:

- Changing brightness should update the LEDs immediately.
- `led_matrix_set_brightness()` only changes the brightness state.
- The application callback calls `led_matrix_render_framebuffer()` after changing brightness to push recalculated pixel values to the LED strip.

Future automatic brightness:

- Add photoresistor or light sensor input.
- Read ambient light with ADC or sensor driver.
- Map ambient light to LED brightness.
- Smooth changes over time to avoid visible jumping.

## UART Control

Potential commands:

```text
PX x y r g b
CLEAR
SHOW
BR value
IMG name
```

Potential flow:

```text
UART command
    |
    v
command parser
    |
    v
framebuffer / image_store / led_matrix
```

## Application State

Later introduce:

- `app_state`
- current mode
- selected image
- brightness
- animation state
- current input source, for example demo loop, HTTP frame, UART command, animation

## Event-Driven Architecture

Events:

```c
EVENT_SET_PIXEL
EVENT_CLEAR
EVENT_SET_BRIGHTNESS
EVENT_SHOW_IMAGE
EVENT_SHOW_RAW_FRAME
EVENT_START_ANIMATION
EVENT_STOP_ANIMATION
```

Future flow:

```text
UART / Wi-Fi / button
        |
        v
command task
        |
        v
event queue
        |
        v
app task
        |
        v
framebuffer
        |
        v
render task
        |
        v
LED strip
```

## Animations

Current status:

- `POST /animation/demo` starts a built-in demo scanner animation.
- `POST /animation` accepts uploaded raw RGB888 animation data.
- Built-in and uploaded animations both expose frames through `animation_source_t`.
- `animation_display_engine` owns one reusable frame buffer and asks the active source for the current frame.

Built-in demo animation path:

```text
HTTP /animation/demo
        |
        v
display_controller
        |
        v
animation_display_engine
        |
        v
render callback
        |
        v
framebuffer + LED matrix
```

Uploaded animation path:

```text
HTTP /animation?frames=N&speedMs=MS&loop=0|1
        |
        v
http_server_app receives raw RGB888 body
        |
        v
display_controller stops current animation if needed
        |
        v
uploaded_animation_store
        |
        v
animation_display_engine
        |
        v
framebuffer + LED matrix
```

Module direction:

- `animation_display_engine`
  - owns timer/task playback
  - owns one reusable frame buffer
  - advances frame index
  - renders through callback
- `animations`
  - procedural scanner, wave, bounce, test patterns
  - no large frame arrays in RAM
- `uploaded_animation_store`
  - stores uploaded frames in RAM for MVP
  - exposes the same frame-source interface to the engine

Current limits:

- Uploaded animation storage is volatile RAM.
- Frame count is capped by `UPLOADED_ANIMATION_MAX_FRAMES`.
- Each uploaded frame must match the active display size.
- For larger/persistent animations, move storage to flash/filesystem or stream/decode one frame at a time.

Future built-in animation ideas:

- blinking
- moving pixel
- two-way scanner
- moving icon
- rainbow
- fade
- animated smiley
- scrolling text as a unified animation source

Planned order:

1. Build animation creation into `tools/pixel-editor.html`. DONE
2. Define editable `led-animation` JSON for save/load/export/import. DONE
3. Keep live upload format as raw RGB888 for ESP simplicity. DONE
4. Decide how to host the HTML editor on ESP32.
5. Later decide persistent animation storage:
   - RAM only
   - LittleFS/SPIFFS
   - compressed custom format
   - GIF or other imported formats converted in browser

## Text Rendering

Text should be treated as a drawing/animation feature, not as a low-level LED matrix feature.

Current building blocks:

- 5x7 bitmap font.
- JSON `/text` endpoint.
- `text_display_config_t` style config:
  - text
  - color
  - speed
- Shared builder converts text/color segments into owned text plus colored spans; engine generates only the visible viewport at the configured display size.

Current endpoint:

```text
POST /text
body: text, color, speed, mode
```

Current short-term JSON shape:

```json
{
  "text": "Hello",
  "color": { "r": 255, "g": 0, "b": 0 },
  "speedMs": 100
}
```

Later, the endpoint should create an animation/state command rather than directly owning render timing.

Future rich text direction:

- DONE: support multiple text segments with separate colors.
- Useful for status displays such as stock/crypto quotes, where symbols and values may need different colors.
- Prefer segment-level coloring over per-character coloring for the first richer format.

Supported segmented payload:

```json
{
  "segments": [
    {
      "text": "AAPL ",
      "color": { "r": 255, "g": 255, "b": 255 }
    },
    {
      "text": "+1.24%",
      "color": { "r": 0, "g": 255, "b": 0 }
    }
  ],
  "speedMs": 100
}
```

Current public segment type:

```c
typedef struct {
    const char *text;
    rgb_t color;
} text_segment_t;
```

## Image Creation Workflow

Preferred built-in asset pipeline:

```text
16x16 PNG
    |
    v
Python converter
    |
    v
C source/header
    |
    v
ESP-IDF firmware
```

Future tool:

- `png_to_c.py`

## Image Upload And Conversion

Raw RGB888 works well for the first live frame endpoint, but it is not necessarily the best long-term format for user-uploaded images.

Current format split:

- Render format:
  - `POST /frame`
  - raw RGB888 bytes
  - length = `width * height * 3`
  - optimized for direct framebuffer rendering
- Document format:
  - `led-image` JSON
  - used by the local editor for save/load/export/import
  - carries metadata and editable pixel data

Current `led-image` v1 document:

```json
{
  "format": "led-image",
  "version": 1,
  "type": "image",
  "width": 16,
  "height": 16,
  "brightness": 35,
  "pixels": [
    [0, 0, 0],
    [255, 0, 0]
  ]
}
```

Possible input formats:

- Raw RGB888 frame:
  - simplest for ESP32
  - no metadata
  - good for live preview
- JSON with metadata and pixel data:
  - easy to inspect/debug
  - larger payload
  - reasonable for small 16x16 images
- PNG/JPEG upload:
  - familiar to users
  - likely better converted in browser or desktop tooling first
  - decoding on ESP32 is possible but more complexity than needed now

Current short-term direction:

```text
PNG/JPEG in browser or local tool
        |
        v
resize/crop to 16x16 or 32x16
        |
        v
convert to RGB888
        |
        v
POST /frame or save/export
```

Current local editor behavior:

- Imports PNG/JPEG/WebP/GIF through a browser file input.
- Uses an offscreen canvas to convert the image to 16x16.
- Supports:
  - crop mode, good for filling the whole matrix
  - fit mode, good for preserving the full image with black margins
- Writes converted pixels into the editable grid.
- Does not automatically send the converted image; the user still clicks `SEND`.

Useful conversion options:

- fit vs crop
- nearest-neighbor vs smooth resize
- brightness/gamma correction
- palette reduction
- preview before send

## Dual Matrix 32x16

Hardware:

```text
ESP32 -> Panel 1 DIN
Panel 1 DOUT -> Panel 2 DIN
```

Configuration:

```c
.width = 32,
.height = 16,
```

Tasks:

- Extend and verify `xy_to_index()`. DONE
- Handle two chained panels. DONE for fixed row-major panel order.
- Test text rendering on 32x16 hardware. DONE
- Test `/frame` from the pixel editor on 32x16 hardware. DONE
- Test uploaded `/animation` on 32x16 hardware. DONE
- Test all four corners.
- Verify orientation and serpentine behavior.

## Persistent Wi-Fi Image Upload

Later endpoints may look like:

```text
POST /images/{name}
GET /images
DELETE /images/{name}
```

Future storage:

- built-in images: firmware / `images.c`
- uploaded images: flash filesystem, for example SPIFFS, LittleFS, or FATFS
- metadata: NVS or a small index file

`image_store` should hide those details from the application.

## Wi-Fi Animations

Future direction:

- Uploaded animations should not require loading every frame into internal DRAM at playback time.
- Current live upload format is raw RGB888 frames with metadata in query params:

```text
POST /animation?frames=N&speedMs=MS&loop=0|1
Content-Type: application/octet-stream
body: [frame0][frame1]...[frameN]
```

- Playback exposes uploaded data through the same `animation_source_t` interface used by procedural animations.
- Storage is RAM for the current MVP.
- Larger or persistent animations should be read from flash/filesystem or decoded one frame at a time.
- Browser-side tools should own complex conversions such as GIF/image/video-to-frames for now.

Future ideas:

- Save animations to flash.
- Web UI hosted from ESP32.
- Animation library.

## Hosting The Web UI On ESP32

Current status:

- DONE: `web/index.html`, `web/style.css`, and `web/app.js` are embedded in firmware.
- GET `/`, `/style.css`, and `/app.js` serve the assets with appropriate content types.
- Hosted UI uses relative REST URLs and reads `/display` on startup.
- Tile dashboard and BACK navigation work on device, with separate frame/animation state and touch drawing tools.
- `tools/pixel-editor.html` remains the legacy standalone version.

Benefits of the implemented hosting:

- The device becomes self-contained.
- User connects to ESP32 IP and opens the editor directly.
- Easier product-like workflow, especially once animation editing exists.
- The browser page and REST API share the same origin, so CORS becomes unnecessary for normal use.

Discovery direction:

- DONE: mDNS allows the device to be opened as:

```text
http://led-display.local
```

- Keep IP address logging as a fallback.
- Optionally display the IP address or setup hint on the matrix later.
- Router-level DNS should not be required for the normal flow.
- On some Windows setups, `.local` discovery may depend on system mDNS support, so direct IP should remain a fallback.

Wi-Fi provisioning direction:

1. On startup, read saved Wi-Fi credentials from NVS.
2. If credentials exist, try STA mode.
3. If credentials are missing or connection fails, start a setup access point:

```text
SSID: LED-display-Setup
```

4. Serve the hosted UI with a Wi-Fi form in Settings.
5. Test submitted credentials while keeping AP available.
6. Save credentials only after successful IP acquisition, then close AP after a short delay.

Startup reads credentials from NVS. Kconfig SSID/password options have been removed.

REST API direction:

- Keep REST endpoints as the boundary between frontend and firmware logic.
- ESP-hosted UI should call the same endpoints already used by the local editor:

```text
GET /display
GET /health
POST /frame
POST /text
POST /animation
POST /brightness
POST /demo
POST /animation/demo
```

- Hosting the UI on ESP32 should not require moving rendering logic into frontend-specific handlers.

Product UI direction:

- DONE: mode dashboard with tiles for:
  - Frame
  - Text
  - Animation
  - Demo
  - Settings
- Each tile opens a focused hash-based view with BACK navigation.
- Responsive layout and explicit drawing tools support phones; the Settings view includes Wi-Fi setup and Forget Network.

Static asset direction:

- The UI does not need to be a single HTML file.
- Preferred source layout:

```text
web/
  index.html
  style.css
  app.js
```

- These files are currently served as embedded assets. Flash filesystem hosting is optional future work.

Possible approaches:

1. Embed minified HTML/CSS/JS into firmware as a static string or binary blob.
   - simplest deployment
   - rebuild firmware to update UI
2. Serve files from LittleFS/SPIFFS.
   - easier UI updates
   - requires partition/filesystem setup
3. Keep local HTML during active development, then package/host later.
   - fastest iteration
   - legacy development option

Recommendation:

- Keep the implemented embedded asset approach; rebuild/flash to update UI.
- Keep mDNS and direct IP fallback.
- Keep the verified provisioning flow. Captive portal and setup-only navigation are optional follow-ups.

# Stretch Goals

- GIF to C converter
- Text rendering with a 5x7 font
- Scrolling text
- Brightness auto-adjustment
- SD card support
- Web UI for uploads
- Snake / Tetris / Conway's Game of Life
- MQTT / Home Assistant integration
