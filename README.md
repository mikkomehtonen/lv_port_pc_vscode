# LLM Speedometer for Radar 360

An LVGL-based desktop simulator and ESP32-S3 firmware project for visualizing
LLM inference throughput. The main view is an analog speedometer for decode
and prefill token rates, with live Basalt metrics and deterministic simulation.
It also includes Radar 360 display/input support and a snow-globe Christmas
view as a fun addition. A third display mode presents an animated mechanical
skeleton clock with an exposed gear train and a sweeping seconds hand.

This project is based on [LVGL](https://github.com/lvgl/lvgl) and the
[LVGL Editor](https://lvgl.io/pro). The desktop simulator runs LVGL in a window
(SDL2, or LVGL's own Win32 driver on Windows) so you can build and debug the
interface without hardware.

- `lvgl/` – LVGL as a git submodule
- `lv_conf.h` – LVGL configuration (SDL2 by default)
- `configs/` – the configurations the LVGL Editor turns into `lv_conf.h`
- `Kconfig` – LVGL's Kconfig plus the UI resolution, read by the LVGL Editor
- `ui/` – export your UI from the LVGL Editor here
- `src/` – C++ application, LLM speedometer, Basalt metrics providers, Radar 360 support, snow-globe and mechanical-clock views
- `.vscode/` – build, run and debug configuration

## Get this fork

This is a personal fork focused on the LLM speedometer. Clone it with:

```bash
git clone --recursive https://github.com/mikkomehtonen/lv_port_pc_vscode.git
```

If you cloned without `--recursive`, run `git submodule update --init`.

## Dependencies

You need **CMake** (≥ 3.16), a **C compiler**, **Python 3** and **SDL2**
(not on Windows, see below). On Linux, circular SDL windows also use the X11
and Xext development files when available. CMake runs a Python script from LVGL to read
`lv_conf.h`. Without Python it still builds: CMake reads `lv_conf.h` with a
simpler fallback and prints a warning.

```bash
# Debian / Ubuntu
sudo apt install build-essential cmake python3 libsdl2-dev
# Arch
sudo pacman -S base-devel cmake python sdl2
# Fedora
sudo dnf install @development-tools cmake python3 SDL2-devel
# macOS
brew install cmake python sdl2
```

### Windows

Use LVGL's built-in Win32 driver. It needs nothing besides the compiler, so
you don't have to install SDL2.

1. Install Visual Studio with the _Desktop development with C++_ workload,
   CMake and [Python 3](https://www.python.org/downloads/) (tick _Add
   python.exe to PATH_).
2. MSVC can't do the step that reads `lv_conf.h`, so also run:

   ```bash
   pip install pcpp
   ```

3. Switch `lv_conf.h` to the Win32 driver, see
   [Use the Win32 driver](#use-the-win32-driver).

If you need SDL2 on Windows anyway, use [MSYS2](https://www.msys2.org/) and
keep `SDL2.dll` (in `C:\msys64\mingw64\bin`) on your `PATH`.

## Build and run

### In VSCode

1. Open the project folder and install the recommended extensions
   (_CodeLLDB_, _clangd_).
2. Press **F5** to build and start debugging.

`Ctrl+Shift+B` only builds; the **Run** task builds and runs without the debugger.

### From the command line

```bash
cmake -B build
cmake --build build -j
cmake --build build --target run
```

The `run` target starts the simulator from the project root, so the `A:ui`
asset path resolves to the `ui/` folder.

## Configuration

### Via lv_conf.h

LVGL is configured in `lv_conf.h`. Edit it and rebuild. CMake reads it again
on the next build.

### Via LVGL Pro

When you create a project with the LVGL Pro Editor, you pick a configuration and
options, and the Editor overwrites `lv_conf.h` with them:

- [`configs/sdl2.defconfig`](configs/sdl2.defconfig): SDL2 window. The default
  `lv_conf.h` uses RGB565 and partial rendering for the instrument and snow-globe views.
- [`configs/windows.defconfig`](configs/windows.defconfig): LVGL's Win32 driver,
  Windows only.
- [`configs/fragments/`](configs/fragments/): the options (logging, monitors,
  asserts, redraw debug).

The window size is `UI_HOR_RES` × `UI_VER_RES`. The Editor writes them into
`lv_conf.h` from the resolution you pick. Without them,
[`src/hal.h`](src/hal.h) uses 360 × 360. Set `UI_ROUND` to `1` for the circular
display framebuffer and, on Linux/X11, a circular SDL window.

### Use the Win32 driver

To run on Windows without SDL2, change these three lines in `lv_conf.h`:

```c
#define LV_USE_OS LV_OS_WINDOWS
#define LV_USE_SDL 0
#define LV_USE_WINDOWS 1
```

`LV_USE_WINDOWS` is inside an `#if LV_USE_OS == LV_OS_WINDOWS` block, so it
only takes effect together with `LV_USE_OS`.

## Application views

The application opens on the **LLM inference speedometer**, the main view of
this project. A medium-length press cycles through the snow-globe view, the
mechanical skeleton clock, and back to the speedometer.

Release before **1 second** for the existing short-press action, or release after
**1 second but before 3 seconds** to switch between views. Holding for **3 seconds**
enters night mode immediately; pressing again wakes the display. Night mode
turns off the backlight, pauses rendering, animations, and Basalt polling without
deep sleep or disabling Wi-Fi, ESPHome API, or OTA. Entry and wake gestures are
consumed so their releases do not trigger another action. A short press in the
snow globe still starts or extends its storm. Short presses in the speedometer
and clock are reserved for future use. Switching views destroys the inactive
view's timer, image, and framebuffers before creating the other view.

### LLM inference speedometer

The speedometer shows decode throughput on a damped analog needle (0–500 tok/s,
one decimal) and prefill throughput on a segmented cyan outer arc (0–10,000
tok/s, integer). It includes a startup self-test and a persistent orange peak-decode
marker that briefly brightens when a new record is reached. The ranges are
compile-time constants (override `RADAR360_DECODE_MAX_TOK_S` and
`RADAR360_PREFILL_MAX_TOK_S` at build time). Rendering is independent of the
metrics provider, so the same instrument works with simulated and live data. A
violet **THINK** warning lamp in the upper-left gap breathes gently while a
thinking phase is active and remains visibly unlit otherwise.
For deterministic simulator screenshots with the simulated provider, set
`RADAR360_METRICS_SCENARIO` to `idle`, `decode`, `prefill`, `both`, `maximum`, or
`thinking`.

### Mechanical skeleton clock

The clock uses the full circular dial with a dark machined chapter ring, Roman
numerals, minute markers, brass and bronze gears, polished-steel pinions, fixed
bridges, screws, bearings, and ruby jewels. Eight gears form two linked trains;
meshing partners rotate in opposite directions at inverse tooth-count ratios.
A separate balance wheel oscillates, and the hour, minute, and thin seconds
hands are continuously synchronized with local time. The seconds hand sweeps
at the animation rate rather than jumping once per second.

The PC simulator uses the system clock and local timezone. The ESP32 firmware
uses ESPHome's SNTP system time and the `timezone` substitution in
`firmware/radar-360.yaml` (currently `Europe/Helsinki`). Set it to the desired
local IANA timezone, for example `Europe/Helsinki`, or POSIX timezone string,
for example `EST5EDT,M3.2.0,M11.1.0`, before compiling. Until SNTP provides a
valid epoch, the hands remain at twelve while the mechanism runs.

The clock targets 30 FPS with two RGB565 framebuffers in PSRAM on ESP32-S3.
The gears advance at 15 poses per second. Each gear completes a revolution
in a whole number of poses determined by its tooth count and drive speed.
The asset generator groups pixels by their repeat period. Where teeth overlap,
the period covers complete turns of both gears. This keeps the gears moving
continuously across the end of each animation strip.

The clock applies the generated changes to the dial and gear buffer, then
recomposes damaged regions of the displayed frame with the balance wheel,
overlays and hands. The animation loop does not allocate. Inactive views
release their timers and rendering resources, and night mode pauses the
clock without catching up its mechanism phase.

### Basalt metrics

The PC simulator defaults to the original simulated workload. Select a real
Basalt server with environment variables when starting it (directly or through
the `run` target):

```bash
RADAR360_METRICS_PROVIDER=basalt \
RADAR360_BASALT_HOST=192.168.10.37 \
RADAR360_BASALT_PORT=1234 \
RADAR360_BASALT_POLL_INTERVAL_MS=500 \
RADAR360_BASALT_TIMEOUT_MS=1500 \
cmake --build build --target run
```

`RADAR360_BASALT_HOST` accepts an IPv4 address or a hostname resolvable by the
host. Its default is `127.0.0.1`; the other defaults are port `1234`, a 500 ms
poll interval, and a 1500 ms timeout. Set `RADAR360_METRICS_PROVIDER=simulated`
to explicitly select the simulator provider.

The provider uses Basalt's `/slots` endpoint for live decode rates and its JSON
`/metrics` response for prefill measurements. Decode is the sum of slots whose
state is `decoding`, covering both thinking and answering. Prefill uses the
`prefill_tok_s_mean` figure Basalt itself reports in the `/metrics` `live`
section — the mean over newly read tokens, excluding the cached prefix — plus
completed-request measurements from uncached prompt tokens and `prompt_ms`.
The `/slots` `prefill_done` counter is deliberately not used for rates: it
counts the whole prompt position including the cached prefix, so deriving a
rate from it overstates prefill throughput by the cache-reuse ratio. During
an active prefill, live-only updates follow the latest valid mean in either
direction; completed measurements retain their existing aggregation. After
prefill ends, the current measurement is held briefly and then fades to zero.
Only a fresh measurement re-arms the hold — a slot still prefilling, a changed
live figure, or a completed request not seen before — because Basalt keeps
reporting the previous live figure while the request decodes, and repeated
polls of that stale figure must not extend the hold. Snapshot freshness is
derived from the poll interval and two bounded HTTP request
timeouts, with scheduling margin. The sample's thinking flag is the OR of any
per-slot `phase: "thinking"` and the `/metrics` `live.phase` fallback; it clears
with invalid, failed, or stale snapshots and requires no additional requests.
Upstream Basalt currently omits `phase` from `/slots`, and `live.phase` describes
only the newest active request. Consequently, exact any-request aggregation
under concurrency requires Basalt to expose per-request phases in slot rows;
the live fallback alone cannot detect an older thinking request hidden by a
newer answering or prompt-reading request. Invalid or incomplete responses,
connection failures, and stale snapshots produce zero rather than simulated
fallback data. Networking and JSON parsing run in one background worker; the LVGL
thread only reads a synchronized snapshot, and polling stops when the
speedometer view is not visible. POSIX uses nonblocking sockets and bounded
asynchronous hostname resolution. ESP-IDF and WinHTTP apply remaining deadlines
between synchronous backend operations; those platform calls remain
best-effort and need on-target validation.

### Radar 360 firmware

The ESPHome configuration is in [`firmware/radar-360.yaml`](firmware/radar-360.yaml).
ESPHome owns LVGL initialization, the MIPI SPI display, input, and the main loop;
the shared C++ application, snow-globe, speedometer, and selectable providers are
included through `esphome.includes`. Range overrides live in
[`src/radar360_config.h`](src/radar360_config.h).

For firmware, change the `metrics_provider`, `basalt_host`, `basalt_port`,
`basalt_poll_interval_ms`, and `basalt_timeout_ms` substitutions at the top of
the YAML. Use an IPv4 address or a DNS name resolvable by the ESP32; a
single-label hostname that only resolves on a development PC is not sufficient.
Set `metrics_provider` to `simulated` to retain the deterministic workload.
The checked-in address is an example for the current lab network and should be
replaced with the actual Basalt server address before deployment.

#### Flash partition layout

The original Radar360 factory layout contains two 5 MiB OTA application
partitions and a 5.875 MiB storage partition that is no longer needed by this
firmware. The custom layout in [`firmware/partitions.csv`](firmware/partitions.csv)
is selected by `partitions: partitions.csv` in
[`firmware/radar-360.yaml`](firmware/radar-360.yaml). It preserves the original
NVS, OTA metadata and PHY initialization partitions, as well as the first
application partition's starting address:

| Partition | Offset | Size |
| --- | --- | --- |
| `nvs` | `0x9000` | `0x6000` |
| `otadata` | `0xF000` | `0x2000` |
| `phy_init` | `0x11000` | `0x1000` |
| `ota_0` | `0x20000` | `0x7F0000` |
| `ota_1` | `0x810000` | `0x7F0000` |

The two OTA application partitions are equally sized at `0x7F0000` (7.9375
MiB), and `ota_1` starts immediately after `ota_0`. Removing the storage
partition increases the maximum firmware size from 5 MiB to 7.9375 MiB, an
increase of approximately 59%. Any contents in the original storage partition
become unavailable after migration.

#### One-time OTA partition migration

Devices still using the factory partition layout must migrate once. This
procedure was successfully performed on physical Radar360 hardware using
ESPHome 2026.12.2. It is only required once per device; subsequent firmware
updates use normal OTA.

> **Warning:** Interrupting power during a partition table update may render
> the device unbootable and require USB recovery. Keep the device connected to
> a stable power supply throughout the update.

Run the Docker commands from the repository root. They use the same ESPHome
image, configuration mount and device address as the existing build scripts;
replace `radar21en.local` if the device has a different address.

1. Temporarily reduce the firmware if necessary so it fits in the factory
   layout's 5 MiB application partition. Add `allow_partition_access: true` to
   the ESPHome OTA platform:

   ```yaml
   ota:
     - platform: esphome
       allow_partition_access: true
       encryption:
   ```

   Build and install the firmware with normal OTA using the same commands as
   `scripts/build.sh` and `scripts/upload.sh`:

   ```bash
   docker run --rm -it \
       -v "$PWD:/config" \
       ghcr.io/esphome/esphome:2026.12.2 \
       compile firmware/radar-360.yaml
   ```

   ```bash
   docker run --rm -it \
       --net=host \
       -v "$PWD:/config" \
       ghcr.io/esphome/esphome:2026.12.2 \
       upload firmware/radar-360.yaml --device radar21en.local
   ```

2. Connect to the device logs and inspect the actual partition table and
   running application partition:

   ```bash
   docker run --rm -it \
       --net=host \
       -v "$PWD:/config" \
       ghcr.io/esphome/esphome:2026.12.2 \
       logs firmware/radar-360.yaml --device radar21en.local
   ```

3. If necessary, perform another normal OTA firmware update with the `upload`
   command from step 1 to switch the running application to `ota_0`.

4. Verify in the logs that the running application is located at `0x20000`.

5. Restore the desired firmware and confirm that `esp32:` contains
   `partitions: partitions.csv`, then compile with the custom partition table
   using the `compile` command from step 1.

6. Upload the compiled partition table over OTA:

   ```bash
   docker run --rm -it \
       --net=host \
       -v "$PWD:/config" \
       ghcr.io/esphome/esphome:2026.12.2 \
       upload --partition-table firmware/radar-360.yaml --device radar21en.local
   ```

7. Wait for the device to reboot successfully. Reconnect to the logs with the
   command from step 2 and verify that the new partition table matches the
   layout above.

8. Remove `allow_partition_access: true` from the OTA configuration and build
   and install the desired firmware using normal OTA with the commands from
   step 1.

### Embedded ESP32 background

On the ESP32, creating the snow-globe view copies the checked-in
[`src/background.cpp`](src/background.cpp) asset into the PSRAM background
buffer instead of calling `render_scene()`.
The 259200-byte, 360 × 360 RGB565 array is read-only flash data; the two large
frame buffers remain in PSRAM. The simulator continues to call `render_scene()`
directly, and no snowflake, input, display, or connectivity behavior changes.

A normal ESPHome compile uses the checked-in asset and needs no separate asset
step. After changing the scene or RGB565 packing in `scene.h/`, regenerate and
verify the asset from the repository root with:

```bash
cmake --build build --target generate_background
cmake --build build --target check_background
```

The host generator compiles the existing `src/scene.cpp`; it does not duplicate
the artwork. `check_background` compares the checked-in file with a fresh render
and validates the RGB565 low-byte-first packing using known colors.

The speedometer has an equivalent generated asset, `src/instrument_background.cpp`.
After changing its artwork, regenerate and verify it with:

```bash
cmake --build build --target generate_instrument_background
cmake --build build --target check_instrument_background
```

The clock stores its dial, sprite atlas, foreground overlay and gear animation
in `src/clock_assets.cpp`. After changing the artwork, gear periods or RGB565
packing, regenerate the assets and run the clock checks.

```bash
cmake --build build --target generate_clock_assets
cmake --build build --target check_clock_assets
cmake --build build --target check_clock
```

`check_clock_assets` compares the generated source with a fresh procedural
render. `check_clock` verifies gear motion across wrap points and compares
decoded frames with the procedural renderer.

Run the deterministic provider and state-transition checks with:

```bash
cmake --build build --target check_simulated_metrics
cmake --build build --target check_basalt_metrics
cmake --build build --target check_basalt_http
```

The Basalt checks cover streaming JSON parsing, bounded retention, historical
baseline suppression, the server-reported live prefill rate, completed
prefill measurements, concurrent decode and prefill, smooth fade-out,
invalidation, stale snapshots, stale live repeats expiring after the hold,
active prefill keeping the peak, and consecutive prefills with identical or
decreasing rates. On POSIX hosts, the HTTP checks cover loopback hostname
resolution, absolute header/body deadlines, and cancellation. The ESP32 copies the
checked-in instrument asset into PSRAM just as it does for
the snow globe; the static scene renderer is not called in firmware builds.

### Snow-globe Christmas view

The snow globe is a fun Christmas addition: a procedural scene with a cozy
cabin, snowy pines, a night sky, and 64 independently moving snowflakes. The
landscape fills the circular display and uses the physical bezel as its frame.
A short mouse click, **Space**, or **Enter** starts a 10-second storm with up to
640 snowflakes, bottom-up lift, and independent turbulent trajectories. The
storm gradually settles back into gentle snowfall; repeated clicks prolong it.
There are no visible controls or debug overlays.

The animation timer targets 30 FPS (33 ms). Two RGB565 frame buffers and all snow
state are allocated during initialization; the animation tick does not allocate.
`platform_alloc()` places the large buffers in PSRAM on ESP32-S3 ports and uses
the desktop heap in the simulator. The simulator forwards mouse, **Space**, and
**Enter** input to the same button state machine used by ESPHome firmware's
GPIO38 input.

## Using your LVGL Editor UI

Export C code from the LVGL Editor into the [`ui/`](ui/) folder. Its library is
detected and linked automatically. The default [`src/main.cpp`](src/main.cpp)
starts the speedometer; to use an exported UI instead, call `ui_init("A:ui")` and
load one of your screens in place of the speedometer startup. See
[using exported C code](https://lvgl.io/docs/pro/integration/using-exported-c-code).

## Support

- LVGL documentation: [https://lvgl.io/docs/open](https://lvgl.io/docs/open)
- LVGL Pro documentation: [https://lvgl.io/docs/pro](https://lvgl.io/docs/pro)
- LVGL forum: [https://forum.lvgl.io](https://forum.lvgl.io)
- Issues: [https://github.com/mikkomehtonen/lv_port_pc_vscode/issues](https://github.com/mikkomehtonen/lv_port_pc_vscode/issues)
