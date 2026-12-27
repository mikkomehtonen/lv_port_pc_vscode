# LVGL PC simulator and Radar 360 firmware

## Desktop build and verification

- From the repository root, configure and build with:
  ```sh
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
  cmake --build build -j
  ```
- Run with `cmake --build build --target run`. The target uses the repository root as its working directory so `A:ui` assets resolve to `ui/`; the executable is `build/bin/lvgl_simulator`.
- No root-level test, lint, or CI workflow is defined. Use a successful CMake build and a GUI smoke test; LVGL's own tests are under `lvgl/`, and `lvgl/AGENTS.md` applies when changing LVGL itself.
- The build needs CMake ≥ 3.16, a C/C++ compiler, and SDL2. Python 3 (plus `pcpp` on MSVC) enables full `lv_conf.h` parsing; otherwise CMake uses its fallback. Do not install missing components automatically—report them.
- In this environment the virtual display is `:99`. LVGL/SDL exposes no AT-SPI elements, so use screenshots and coordinate input, with `xdotool` for window geometry; keyboard tests use X11 keysyms `space` and `Return`.
- Root VS Code `Configure` → `Build` → `Run` tasks match the commands above. The `UI Simulator` tasks reference absent `ui/sim`; use them only when that exported project exists.

## Architecture and configuration

- `src/main.cpp` is the host entrypoint; `src/hal.c`/`src/hal.h` own simulator display, input, and timing. ESPHome owns firmware LVGL setup and its main loop, and includes the shared app/snow-globe code without host `main.cpp`, `hal.c`, or SDL.
- `lv_conf.h` configures the simulator. The LVGL Editor can overwrite it from `manifest.json`, `Kconfig`, and `configs/*.defconfig`. `lvgl/` is a git submodule; if missing, report it and ask before initializing it. Keep application changes outside it.
- `ui/` currently contains only its README. A `ui/CMakeLists.txt` links `lib-ui` and defines `HAS_UI`, but does not replace the default snow-globe startup; exported UI integration must be explicit.
- The default display is circular 360 × 360 (`UI_HOR_RES`, `UI_VER_RES`, `UI_ROUND`). Linux/X11 can shape the SDL window only with X11/Xext; otherwise it remains rectangular.

## Snow globe and generated background

- Preserve the 64-calm/640-storm particle populations, 30 FPS target, and circular containment. Calm dirty rectangles and one bounded storm invalidation are deliberate performance behavior.
- `src/background.cpp` is generated; do not hand-edit it. After changing `src/scene.cpp` or RGB565 packing in `src/scene.h`, run from the repository root in this order:
  ```sh
  cmake --build build --target generate_background
  cmake --build build --target check_background
  ```
- The checked-in asset is 259200 bytes (360 × 360 RGB565). ESP32 copies it into PSRAM instead of calling `render_scene()`; the simulator renders directly. `platform_alloc()` places the two large buffers in PSRAM on ESP32 and the desktop heap on the host—preserve that architecture rather than adding a runtime renderer or another full-screen framebuffer.

## ESP32 firmware

- In shared C++ code, account for integer type differences between the desktop and ESP32-S3 toolchains. On Xtensa, `uint32_t` can be `unsigned long` while `0u` is `unsigned int`. A lambda returning both fails return type deduction even when both types are 32 bits wide. Specify the return type explicitly (e.g. `[]() -> uint32_t`) or use typed literals such as `uint32_t{0}`. Check for the same mismatch in template calls such as `std::min` and `std::max`.
- Docker is not available in this environment, so the helper scripts in `scripts/` (`build.sh`, `upload.sh`, and `logs.sh`) cannot be used. Do not install Docker automatically.
- When the environment-specific paths below are available, use the existing ESPHome `2026.12.2` installation and its local caches for a compile-only build of the ESP32-S3 firmware from the repository root:
  ```sh
  ESPHOME_DATA_DIR=/tmp/opencode/esphome-data-opencode \
  ESPHOME_BUILD_PATH=/tmp/opencode/esphome-build-opencode \
  /tmp/opencode/esphome-2026.12.2/bin/esphome compile firmware/radar-360.yaml
  ```
  The hardware binaries are written under `/tmp/opencode/esphome-build-opencode/radar21en/build/`, including `radar21en.bin`, `firmware.elf`, `firmware.factory.bin`, and `firmware.ota.bin`. This command only compiles; it does not upload or flash the device.
- `/tmp/opencode` is temporary and may be empty after a reboot; these paths are not repository assets. The command assumes the ESPHome executable and cached ESP-IDF toolchain are still present, although ESPHome can create the data and build output directories. If the executable or caches are missing, report the unavailable firmware toolchain rather than installing it automatically. On a Docker-enabled machine, `./scripts/build.sh` is the alternative pinned build path.
- Compile-only verification must not run `./scripts/upload.sh` (which uploads to `radar21en.local`) or flash firmware.
- Treat `firmware/radar-360.yaml` as the hardware contract: preserve rotation `90`, display initialization and GPIOs, Wi-Fi/encrypted API/OTA, captive portal, and safe mode. Keep `LV_INV_BUF_SIZE=320`; the default 32 slots can turn calm partial redraws into full-screen refreshes.
- Do not edit `firmware/secrets.yaml` or `orig/`; they contain credentials and stock firmware artifacts. An ESPHome compile does not validate physical display, button, PSRAM, or network behavior.

## Embedded graphics and performance constraints

The Radar360 targets an ESP32-S3 with limited CPU performance and internal RAM. Successful execution in the desktop simulator does not guarantee successful execution on the physical device.

Follow these rules when implementing new display modes:

- Generate complex static backgrounds, decorative elements, textures and sprite atlases at build time.
- Reuse the existing graphics asset generation infrastructure.
- Do not generate complex graphical assets during view creation or device startup.
- Restrict runtime rendering to elements that actually change or animate.
- Avoid large temporary allocations and expensive per-pixel calculations on the embedded target.
- Minimize display invalidation areas.
- Aim for smooth 30 FPS animation on the physical device.
- Suspend animations and unnecessary processing when a view is hidden or night mode is active.
- Inspect existing display modes for established rendering and lifecycle patterns before implementing new ones.

### Lessons learned

Runtime generation of complex graphical assets has previously caused problems on the physical Radar360, even when the same implementation worked correctly in the desktop simulator.

Moving background generation to build time resolved the original snow globe initialization problem.

Build-time asset generation should therefore be the default architectural choice for new graphically complex display modes.

Do not reduce visual quality unnecessarily to meet hardware constraints. Prefer moving computationally expensive work from runtime to build time.
