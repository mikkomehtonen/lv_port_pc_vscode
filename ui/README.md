# ui/

Put the C code exported from the **LVGL Editor** here.

When you export a project, the Editor drops a set of `.c`/`.h` files plus a
`CMakeLists.txt` (that builds a `lib-ui` target) and your assets into this
folder. The top-level `CMakeLists.txt` detects `ui/CMakeLists.txt`
automatically, links `lib-ui`, and defines `HAS_UI` for integrations. The default
`src/main.cpp` starts the snow globe. To use the exported UI instead, include
`ui/ui.h`, call `ui_init("A:ui")`, and load a screen in place of that startup:

```c
#include "ui/ui.h"

ui_init("A:ui");
lv_screen_load(your_screen_create());
```

Until you export something, this folder only contains this README and the
project still builds and runs the snow globe.
