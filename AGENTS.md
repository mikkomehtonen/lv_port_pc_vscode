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

- Compile from the repository root with `./scripts/build.sh`; it uses Docker with ESPHome pinned to `2026.12.2`. Compile-only verification must not run `./scripts/upload.sh` (which uploads to `radar21en.local`) or flash firmware.
- Treat `firmware/radar-360.yaml` as the hardware contract: preserve rotation `90`, display initialization and GPIOs, Wi-Fi/encrypted API/OTA, captive portal, safe mode, and the 20-second startup delay. Keep `LV_INV_BUF_SIZE=320`; the default 32 slots can turn calm partial redraws into full-screen refreshes.
- Do not edit `firmware/secrets.yaml` or `orig/`; they contain credentials and stock firmware artifacts. An ESPHome compile does not validate physical display, button, PSRAM, or network behavior.
