# SIMD kernels for the ESP32-S31 PIE (xespv: eight 128-bit q registers),
# with C versions of the same functions for other targets and for checking
# (simd.h). The PIE versions run on the component's own task (core 1).
if(CONFIG_SOC_CPU_HAS_PIE)
    set(simd_srcs "simd_pie.S" "simd.c")
else()
    set(simd_srcs "simd.c")
endif()
idf_component_register(
    SRCS ${simd_srcs}
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_timer
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
