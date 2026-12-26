# ComInkOS Plus skeleton: vendor board drivers (v2.0.80) + bring-up app.
set(BOARD_DIR "boards/metalio-e-ink4-plus")
set(BOARD_TYPE "metalio-e-ink4-plus")

file(GLOB BOARD_SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/bus/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/display/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/display/waveforms/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/display/output_lcd/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/display/output_common/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/input/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/${BOARD_DIR}/periph/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/boards/common/power/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/boards/common/power/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/boards/common/sensor/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/boards/common/storage/*.cc"
)

file(GLOB APP_SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/app/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/viewer/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/compat/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.cc"
    "${CMAKE_CURRENT_SOURCE_DIR}/shelf/*.cc"
)

idf_component_register(
    SRCS
        "app_main.cc"
        "settings.cc"
        ${APP_SRCS}
        ${BOARD_SRCS}
    INCLUDE_DIRS
        "."
        "app"
        "viewer"
        "compat"
        "ui"
        "shelf"
        "boards/common/audio"
        "boards/common/power"
        "boards/common/sensor"
        "boards/common/storage"
        "${BOARD_DIR}"
        "${BOARD_DIR}/bus"
        "${BOARD_DIR}/display"
        "${BOARD_DIR}/display/waveforms"
        "${BOARD_DIR}/display/output_lcd"
        "${BOARD_DIR}/display/output_common"
        "${BOARD_DIR}/input"
        "${BOARD_DIR}/periph"
    PRIV_REQUIRES
        app_update
        miniz
        epub
        text_font
        page_image
        simd
        ui_font
        esp_adc
        esp_driver_dma
        esp_driver_gpio
        esp_driver_i2c
        esp_driver_jpeg
        esp_driver_ppa
        esp_driver_ledc
        esp_driver_rmt
        esp_driver_sdmmc
        esp_driver_uart
        esp_event
        esp_hal_i2s
        esp_hal_lcd
        esp_hal_rmt
        esp_hw_support
        esp_lcd
        esp_mm
        esp_partition
        esp_psram
        esp_timer
        fatfs
        nvs_flash
        sdmmc
        esp_driver_usb_serial_jtag
        esp_hal_usb
        espressif__esp_tinyusb
)

# FreeType (book fonts from the SD card's TTF, components/text_font): built
# for speed like the vendor's (glyph loading and rasterizing use jump tables),
# as the FreeType test build measured it (docs/epub-ja.md).
if(TARGET freetype)
    target_compile_options(freetype PRIVATE -O2 -fjump-tables -ftree-switch-conversion)
endif()

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BOARD_TYPE="${BOARD_TYPE}"
)

# The app is built for speed (-O2) like the image components; the rest of
# ESP-IDF keeps -Os. This covers the vendor board drivers and EPDiy too.
# -DCIP_MAIN_OS=1 builds it with -Os again, to compare.
if(NOT CIP_MAIN_OS)
    target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
endif()

# Boot-time comparison of the page pipeline choices (main/app/bench.cc):
# idf.py -DCIP_BENCH=1 build (all choices; deletes the page store) or =2
# (quick: SD speed and page turns while pages are prepared; store kept).
# Normal builds leave it out.
if(CIP_BENCH)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_BENCH=${CIP_BENCH})
endif()

# Every page prepared twice, with and without the SIMD kernels, and compared
# (main/viewer/page_cache.cc): idf.py -DCIP_VERIFY=1 build. Read-ahead takes
# twice as long. Back to normal: -DCIP_VERIFY=0 reconfigure.
if(CIP_VERIFY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_VERIFY=1)
endif()

# Ghosting investigation (main/app/ghost_test.h): idf.py -DCIP_GHOST=1 build
# starts on a test screen (previous black / white -> gray bands; VCOM,
# longer GC16 tables and other sequences to choose) and logs the panel
# temperature with every update. Back to normal: -DCIP_GHOST=0 reconfigure.
if(CIP_GHOST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_GHOST=1)
endif()

# The vendor's S31 light sleep workarounds (boards/common/power_policy/s31_sleep:
# three --wrap'ed ESP-IDF functions that only act inside a light sleep, a
# patched copy of pmu_sleep.c in the build folder (light sleep lines only),
# the boot bias setting). In every build since the sleep became a light
# sleep (docs/power-ja.md; main/app/light_sleep.cc).
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/boards/common/power_policy/s31_sleep")
include("${CMAKE_CURRENT_LIST_DIR}/boards/common/power_policy/s31_sleep/s31_sleep_sdk.cmake")

# Light sleep test build (docs/development-ja.md 2.5): idf.py
# -B build-sleeptest -DCIP_SLEEPTEST=1 build starts on main/app/sleep_test.cc
# (sleep -> wake -> checks, repeated, with the sleep the app uses).
if(CIP_SLEEPTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_SLEEPTEST=1)
endif()

# Audio test build (docs/development-ja.md): idf.py --preview
# -B build-audiotest -DCIP_AUDIOTEST=1 build starts on main/app/audio_test.cc
# (BH1098 AT mode 1, I2S as the slave, tones through the speaker). The I2S
# driver is linked in this build only (it is already among the build's
# components, so the normal build is left as it is).
if(CIP_AUDIOTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_AUDIOTEST=1)
    idf_component_get_property(_i2s_lib esp_driver_i2s COMPONENT_LIB)
    target_link_libraries(${COMPONENT_LIB} PRIVATE ${_i2s_lib})
endif()

# Panel updates that fail on purpose (main/viewer/page_view.cc): idf.py
# -DCIP_FAULT=K build makes every 4th update fail K times in a row;
# -DCIP_FAULT_OLD=1 with it brings back the handling before 2026-11-22.
# Back to normal: -DCIP_FAULT=0 -DCIP_FAULT_OLD=0 reconfigure.
if(CIP_FAULT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_FAULT=${CIP_FAULT})
    if(CIP_FAULT_OLD)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE CIP_FAULT_OLD=1)
    endif()
endif()
