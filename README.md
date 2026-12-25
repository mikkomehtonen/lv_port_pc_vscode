# LVGL Simulator for VSCode

A minimal, ready-to-debug PC simulator for [LVGL](https://github.com/lvgl/lvgl)
and the [LVGL Editor](https://lvgl.io/pro). It runs LVGL in a desktop window
(SDL2, or LVGL's own Win32 driver on Windows) so you can build and debug
embedded GUIs without any hardware.

- `lvgl/` – LVGL as a git submodule
- `lv_conf.h` – LVGL configuration (SDL2 by default)
- `configs/` – the configurations the LVGL Editor turns into `lv_conf.h`
- `Kconfig` – LVGL's Kconfig plus the UI resolution, read by the LVGL Editor
- `ui/` – export your UI from the LVGL Editor here
- `src/` – C++ application, display/input setup, snow globe, and throughput instrument views
- `.vscode/` – build, run and debug configuration

## Get the project

```bash
git clone --recursive https://github.com/lvgl/lv_port_pc_vscode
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
  `lv_conf.h` uses RGB565 and partial rendering for the snow globe.
- [`configs/windows.defconfig`](configs/windows.defconfig): LVGL's Win32 driver,
  Windows only.
- [`configs/fragments/`](configs/fragments/): the options (logging, monitors,
  asserts, redraw debug).

The window size is `UI_HOR_RES` × `UI_VER_RES`. The Editor writes them into
`lv_conf.h` from the resolution you pick. Without them,
[`src/hal.h`](src/hal.h) uses 360 × 360. Set `UI_ROUND` to `1` for the circular
snow-globe framebuffer and, on Linux/X11, a circular SDL window.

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

The default application starts a procedural Christmas snow globe with a cozy
cabin, snowy pines, a night sky, and 64 independently moving snowflakes. The
landscape fills the circular display and uses the physical bezel as its frame.
A short mouse click, **Space**, or **Enter** starts a 10-second storm with up to
640 snowflakes, bottom-up lift, and independent turbulent trajectories. The storm
gradually settles back into gentle snowfall; repeated clicks prolong it. There
are no visible controls or debug overlays.

The animation timer targets 30 FPS (33 ms). Two RGB565 frame buffers and all snow
state are allocated during initialization; the animation tick does not allocate.
`platform_alloc()` places the large buffers in PSRAM on ESP32-S3 ports and uses
the desktop heap in the simulator. The simulator forwards mouse, **Space**, and
**Enter** input to the same display-mode action. ESPHome firmware maps the GPIO38
short press to that action through its native LVGL keypad input.

A **700 ms long press** (hold **Enter**, **Space**, the mouse button, or GPIO38)
switches between the snow globe and the LLM inference speedometer. A short press
in the snow globe still starts or extends its storm. Short presses in the
speedometer are reserved for future use. Switching views destroys the inactive
view's timer, image, and framebuffers before creating the other view.

The speedometer shows decode throughput on a damped analog needle (0–500 tok/s,
one decimal) and prefill throughput on a segmented cyan outer arc (0–20,000
tok/s, integer). It includes a startup self-test, peak-hold marker, and a
continuous simulated coding-agent workload. The ranges are compile-time
constants (override `RADAR360_DECODE_MAX_TOK_S` and
`RADAR360_PREFILL_MAX_TOK_S` at build time); automatic scaling
and real inference/network providers are intentionally not implemented yet.
The provider is separate from rendering so a real metrics source can be added
later. For deterministic simulator screenshots, set
`RADAR360_METRICS_SCENARIO` to `idle`, `decode`, `prefill`, `both`, or `maximum`.

The ESPHome configuration is in [`firmware/radar-360.yaml`](firmware/radar-360.yaml).
ESPHome owns LVGL initialization, the MIPI SPI display, input, and the main loop;
the shared C++ application, snow-globe, speedometer, and simulated provider are
included through `esphome.includes`. Range overrides live in
[`src/radar360_config.h`](src/radar360_config.h).

### Embedded ESP32 background

The ESP32 startup copies the checked-in [`src/background.cpp`](src/background.cpp)
asset into the PSRAM background buffer instead of calling `render_scene()`.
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

Run the deterministic provider checks with `cmake --build build --target check_simulated_metrics`.
The ESP32 copies the checked-in instrument asset into PSRAM just as it does for
the snow globe; the static scene renderer is not called in firmware builds.

## Using your LVGL Editor UI

Export C code from the LVGL Editor into the [`ui/`](ui/) folder. Its library is
detected and linked automatically. The default [`src/main.cpp`](src/main.cpp)
starts the snow globe; to use an exported UI instead, call `ui_init("A:ui")` and
load one of your screens in place of the snow-globe startup. See
[using exported C code](https://lvgl.io/docs/pro/integration/using-exported-c-code).

## Support

- LVGL documentation: [https://lvgl.io/docs/open](https://lvgl.io/docs/open)
- LVGL Pro documentation: [https://lvgl.io/docs/pro](https://lvgl.io/docs/pro)
- LVGL forum: [https://forum.lvgl.io](https://forum.lvgl.io)
- Issues: [https://github.com/lvgl/lv_port_pc_vscode/issues](https://github.com/lvgl/lv_port_pc_vscode/issues)
