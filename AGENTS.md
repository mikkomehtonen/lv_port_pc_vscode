# LVGL PC simulator

## Build, run, and verify

- From the repository root, configure and build with:
  ```sh
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
  cmake --build build -j
  ```
- Run with `cmake --build build --target run`. The target uses the repository root as its working directory so `A:ui` assets resolve to `ui/`. The executable is `build/bin/lvgl_simulator`.
- No root-level test, lint, or CI workflow is defined. Use a successful CMake build and a GUI smoke test; LVGL's own tests are under `lvgl/`.
- In this environment the virtual display is `:99`. LVGL/SDL exposes no AT-SPI elements, so `agent-gui` may find no accessibility windows; use screenshots and coordinate input, with `xdotool` for window geometry.

## Layout and configuration

- `src/main.c` is the application entrypoint. `src/hal.c` and `src/hal.h` own display/input setup and simulator defaults.
- `lv_conf.h` drives LVGL configuration. The LVGL Editor can overwrite it from `manifest.json`, `Kconfig`, and `configs/*.defconfig`.
- `lvgl/` is a git submodule. If it is missing, report it and ask before running `git submodule update --init`. Keep application changes outside it; `lvgl/AGENTS.md` applies when changing LVGL itself.
- `ui/` is optional LVGL Editor output. A `ui/CMakeLists.txt` automatically adds `lib-ui` and defines `HAS_UI`; without it, `main.c` runs the widgets demo.
- The default display is circular 360 × 360 (`UI_HOR_RES`, `UI_VER_RES`, and `UI_ROUND`). Linux/X11 can shape the SDL window only when X11/Xext are available; otherwise CMake warns and the OS window remains rectangular.

## Environment and editor gotchas

- The default build needs CMake ≥ 3.16, a C/C++ compiler, and SDL2. Python 3 (plus `pcpp` on MSVC) enables full `lv_conf.h` parsing; without it, CMake uses a fallback. Do not install missing components automatically—report them.
- Use the root VS Code `Configure` → `Build` → `Run` tasks. The `UI Simulator` tasks reference `ui/sim`, which is absent in this checkout; use them only when that exported project exists.
- `build/` is generated and ignored. `build/compile_commands.json` is used by clangd.
