cmake_minimum_required(VERSION 3.16)
project(lvgl_simulator C CXX)

# Build with debug symbols by default (so breakpoints work) unless the user
# picked a build type. Multi-config generators (Visual Studio) ignore this.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Folder containing the C code exported from the LVGL Editor.
set(UI_DIR "${CMAKE_SOURCE_DIR}/ui" CACHE PATH "Folder with the UI exported from the LVGL Editor")

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(EXECUTABLE_OUTPUT_PATH "${CMAKE_BINARY_DIR}/bin")

# LVGL is UTF-8; MSVC would otherwise read it in the system code page.
if(MSVC)
  add_compile_options(/utf-8)
  # Incremental linking routes every call through a jmp stub that the debugger steps into.
  add_link_options(/INCREMENTAL:NO)
endif()

# ---------------------------------------------------------------------------
#  LVGL (git submodule) configured by ./lv_conf.h
#
#  The LVGL Editor overwrites lv_conf.h with the config picked from
#  manifest.json. Without the Editor, edit it directly.
# ---------------------------------------------------------------------------
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/lvgl/CMakeLists.txt")
  message(FATAL_ERROR "The lvgl submodule is missing. Run:\n  git submodule update --init")
endif()

set(LV_CONF "${CMAKE_SOURCE_DIR}/lv_conf.h")
set(LV_BUILD_CONF_PATH "${LV_CONF}" CACHE PATH "" FORCE)

# LVGL reads lv_conf.h into the CONFIG_LV_* variables used below with a Python
# script, and links what lv_conf.h enables, e.g. SDL2 when LV_USE_SDL is set.
# With MSVC the script also needs the pcpp Python package.
find_package(Python COMPONENTS Interpreter QUIET)
set(_python_ok ${Python_Interpreter_FOUND})
if(_python_ok AND MSVC)
  execute_process(COMMAND ${Python_EXECUTABLE} -c "import pcpp"
                  RESULT_VARIABLE _pcpp_result OUTPUT_QUIET ERROR_QUIET)
  if(NOT _pcpp_result EQUAL 0)
    set(_python_ok FALSE)
  endif()
endif()

if(_python_ok)
  set(LV_BUILD_SET_CONFIG_OPTS ON CACHE BOOL "parse lv_conf.h" FORCE)
else()
  message(WARNING
    "Fallback mode: Python 3 was not found (or the pcpp package WITH msvc), so "
    "lv_conf.h is read with a simple regex instead a more reliable mechanizm."
    "Install Python 3 (with MSVC also run: `pip install pcpp`) and configure again.")
  set(LV_BUILD_SET_CONFIG_OPTS OFF CACHE BOOL "parse lv_conf.h" FORCE)

  # The same symbols LVGL's scripts/generate_cmake_variables.py exports.
  file(STRINGS "${LV_CONF}" _conf_lines
       REGEX "^#define +(LV_USE|LV_BUILD|LV_[0-9A-Z_]+_USE)[0-9A-Z_]* +[01] *$")
  foreach(_line IN LISTS _conf_lines)
    string(REGEX REPLACE "^#define +([0-9A-Z_]+) +([01]) *$" "\\1;\\2" _pair "${_line}")
    list(GET _pair 0 _name)
    list(GET _pair 1 _value)
    set(CONFIG_${_name} ${_value})
  endforeach()

  # LVGL declares some of these with option() and a default. Let option()
  # keep the values set above instead of replacing them with that default.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  # Configure again when lv_conf.h changes.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LV_CONF}")
endif()

add_subdirectory(lvgl)

# X11's shape extension lets the SDL simulator use a circular window on Linux.
# Keep the LVGL circular screen working if these optional development files are absent.
set(HAS_X11_SHAPE 0)
set(X11_SHAPE_LIBS "")
if(UNIX AND NOT APPLE AND CONFIG_LV_USE_SDL)
    find_package(X11 QUIET)
    if(X11_FOUND AND X11_Xext_FOUND)
        set(HAS_X11_SHAPE 1)
        list(APPEND X11_SHAPE_LIBS X11::X11 X11::Xext)
    else()
        message(WARNING "X11/Xext was not found; the SDL window will remain rectangular")
    endif()
endif()

set(BACKEND_LIBS "")
if(CONFIG_LV_USE_WINDOWS)
  # LVGL's Win32 driver only needs the Win32 GDI libraries.
  list(APPEND BACKEND_LIBS gdi32 user32)
endif()
if(WIN32)
  # The Basalt HTTP backend uses WinHTTP for both Windows LVGL backends.
  list(APPEND BACKEND_LIBS winhttp)
endif()

set(DEMO_LIBS "")
if(CONFIG_LV_BUILD_DEMOS)
  list(APPEND DEMO_LIBS lvgl::demos)
endif()

# ---------------------------------------------------------------------------
#  UI exported from the LVGL Editor (optional)
#
#  The exported code ships its own CMakeLists.txt that builds a `lib-ui`
#  target. It is picked up automatically when present.
# ---------------------------------------------------------------------------
set(UI_LIB "")
if(EXISTS "${UI_DIR}/CMakeLists.txt")
  message(STATUS "Found exported UI project in: ${UI_DIR}")
  add_subdirectory(${UI_DIR} ${CMAKE_BINARY_DIR}/ui)
  set(UI_LIB lib-ui)
endif()

# ---------------------------------------------------------------------------
#  Application
# ---------------------------------------------------------------------------
add_executable(${PROJECT_NAME}
  src/main.cpp
  src/hal.c
  src/app.cpp
  src/platform.cpp
  src/snow_globe.cpp
  src/scene.cpp
  src/instrument_scene.cpp
  src/simulated_metrics.cpp
  src/basalt_metrics.cpp
  src/basalt_http.cpp
  src/speedometer.cpp
  src/clock.cpp
  src/clock_scene.cpp
  src/clock_assets.cpp)
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR} ${X11_INCLUDE_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE lvgl ${DEMO_LIBS} ${UI_LIB} ${BACKEND_LIBS} ${X11_SHAPE_LIBS})

# Keep the exe in bin/, not bin/<config>/, where .vscode/launch.json expects it.
set_target_properties(${PROJECT_NAME} PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<0:>")

if(UI_LIB)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_UI=1)
endif()

if(HAS_X11_SHAPE)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_X11_SHAPE=1)
endif()

if(WIN32)
  # Keep a console window so LVGL's log output is visible.
  if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE "/SUBSYSTEM:CONSOLE")
  else()
    target_link_options(${PROJECT_NAME} PRIVATE "-mconsole")
  endif()
else()
  target_link_libraries(${PROJECT_NAME} PRIVATE m pthread)
endif()

# Host-only generator for the ESP32's checked-in background asset. The normal
# simulator and ESPHome builds do not need to regenerate it.
add_executable(background_generator EXCLUDE_FROM_ALL
  tools/generate_background.cpp
  src/scene.cpp)
target_include_directories(background_generator PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(background_generator PRIVATE lvgl)

add_custom_target(generate_background
  COMMAND $<TARGET_FILE:background_generator> ${CMAKE_SOURCE_DIR}/src/background.cpp
  DEPENDS background_generator src/scene.cpp src/scene.h src/background.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_custom_target(check_background
  COMMAND $<TARGET_FILE:background_generator> --check ${CMAKE_SOURCE_DIR}/src/background.cpp
  DEPENDS background_generator src/scene.cpp src/scene.h src/background.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

# The instrument uses the same checked-in RGB565 asset convention. Its host
# renderer is only needed by the simulator and by explicit asset generation.
add_executable(instrument_background_generator EXCLUDE_FROM_ALL
  tools/generate_instrument_background.cpp
  src/instrument_scene.cpp)
target_include_directories(instrument_background_generator PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(instrument_background_generator PRIVATE lvgl)

add_custom_target(generate_instrument_background
  COMMAND $<TARGET_FILE:instrument_background_generator> ${CMAKE_SOURCE_DIR}/src/instrument_background.cpp
  DEPENDS instrument_background_generator src/instrument_scene.cpp src/instrument_scene.h
          src/instrument_background.h src/scene.h src/radar360_config.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_custom_target(check_instrument_background
  COMMAND $<TARGET_FILE:instrument_background_generator> --check ${CMAKE_SOURCE_DIR}/src/instrument_background.cpp
  DEPENDS instrument_background_generator src/instrument_scene.cpp src/instrument_scene.h
          src/instrument_background.h src/scene.h src/radar360_config.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

# The clock keeps its procedural renderer as the asset generator's source of
# truth. The firmware and simulator copy the resulting read-only assets instead
# of repeating the expensive dial and sprite construction during view creation.
add_executable(clock_assets_generator EXCLUDE_FROM_ALL
  tools/generate_clock_assets.cpp
  src/clock_scene.cpp)
target_include_directories(clock_assets_generator PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(clock_assets_generator PRIVATE lvgl)

add_custom_target(generate_clock_assets
  COMMAND $<TARGET_FILE:clock_assets_generator> ${CMAKE_SOURCE_DIR}/src/clock_assets.cpp
  DEPENDS clock_assets_generator tools/generate_clock_assets.cpp src/clock_scene.cpp
          src/clock_scene.h src/clock_assets.h src/scene.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_custom_target(check_clock_assets
  COMMAND $<TARGET_FILE:clock_assets_generator> --check ${CMAKE_SOURCE_DIR}/src/clock_assets.cpp
  DEPENDS clock_assets_generator tools/generate_clock_assets.cpp src/clock_scene.cpp
          src/clock_scene.h src/clock_assets.h src/scene.h
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

# Deterministic host checks for the shared snow-globe particle simulation.
add_executable(snow_globe_tests EXCLUDE_FROM_ALL
  tests/snow_globe_test.cpp
  src/snow_globe.cpp
  src/platform.cpp
  src/scene.cpp)
target_include_directories(snow_globe_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(snow_globe_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(snow_globe_tests PRIVATE m pthread)
endif()

add_custom_target(check_snow_globe
  COMMAND $<TARGET_FILE:snow_globe_tests>
  DEPENDS snow_globe_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(simulated_metrics_tests EXCLUDE_FROM_ALL
  tests/simulated_metrics_test.cpp
  src/simulated_metrics.cpp)
target_include_directories(simulated_metrics_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT WIN32)
  target_link_libraries(simulated_metrics_tests PRIVATE m pthread)
endif()

add_custom_target(check_simulated_metrics
  COMMAND $<TARGET_FILE:simulated_metrics_tests>
  DEPENDS simulated_metrics_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(basalt_metrics_tests EXCLUDE_FROM_ALL
  tests/basalt_metrics_test.cpp
  src/basalt_metrics.cpp
  src/basalt_http.cpp)
target_include_directories(basalt_metrics_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT WIN32)
  target_link_libraries(basalt_metrics_tests PRIVATE m pthread)
else()
  target_link_libraries(basalt_metrics_tests PRIVATE winhttp)
endif()

add_custom_target(check_basalt_metrics
  COMMAND $<TARGET_FILE:basalt_metrics_tests>
  DEPENDS basalt_metrics_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

if(NOT WIN32)
  add_executable(basalt_http_tests EXCLUDE_FROM_ALL
    tests/basalt_http_test.cpp
    src/basalt_http.cpp)
  target_include_directories(basalt_http_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(basalt_http_tests PRIVATE pthread)
  add_custom_target(check_basalt_http
    COMMAND $<TARGET_FILE:basalt_http_tests>
    DEPENDS basalt_http_tests
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    VERBATIM)
endif()

add_executable(speedometer_tests EXCLUDE_FROM_ALL
  tests/speedometer_test.cpp
  src/speedometer.cpp
  src/instrument_scene.cpp
  src/simulated_metrics.cpp
  src/platform.cpp
  src/scene.cpp)
target_include_directories(speedometer_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(speedometer_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(speedometer_tests PRIVATE m pthread)
endif()

add_custom_target(check_speedometer
  COMMAND $<TARGET_FILE:speedometer_tests>
  DEPENDS speedometer_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(application_tests EXCLUDE_FROM_ALL
  tests/application_test.cpp
  src/app.cpp)
target_include_directories(application_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(application_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(application_tests PRIVATE m pthread)
endif()

add_custom_target(check_application
  COMMAND $<TARGET_FILE:application_tests>
  DEPENDS application_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(clock_tests EXCLUDE_FROM_ALL
  tests/clock_test.cpp
  src/app.cpp
  src/clock.cpp
  src/clock_scene.cpp
  src/clock_assets.cpp
  src/platform.cpp
  src/scene.cpp)
target_include_directories(clock_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(clock_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(clock_tests PRIVATE m pthread)
endif()

add_custom_target(check_clock
  COMMAND $<TARGET_FILE:clock_tests>
  DEPENDS clock_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(button_tests EXCLUDE_FROM_ALL
  tests/button_test.cpp
  src/app.cpp)
target_include_directories(button_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(button_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(button_tests PRIVATE m pthread)
endif()

add_custom_target(check_button
  COMMAND $<TARGET_FILE:button_tests>
  DEPENDS button_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

add_executable(view_lifecycle_tests EXCLUDE_FROM_ALL
  tests/view_lifecycle_test.cpp
  src/app.cpp
  src/snow_globe.cpp
  src/speedometer.cpp
  src/instrument_scene.cpp
  src/simulated_metrics.cpp
  src/platform.cpp
  src/scene.cpp)
target_include_directories(view_lifecycle_tests PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(view_lifecycle_tests PRIVATE lvgl)
if(NOT WIN32)
  target_link_libraries(view_lifecycle_tests PRIVATE m pthread)
endif()

add_custom_target(check_view_lifecycle
  COMMAND $<TARGET_FILE:view_lifecycle_tests>
  DEPENDS view_lifecycle_tests
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

# Run from the project root so the "A:ui" asset path resolves to ui/.
add_custom_target(run
  COMMAND $<TARGET_FILE:${PROJECT_NAME}>
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  DEPENDS ${PROJECT_NAME}
  VERBATIM)
