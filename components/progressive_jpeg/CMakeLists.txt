# Progressive JPEG to 8-bit gray, from ComInkOS lib/ProgressiveJpeg.
idf_component_register(
    SRCS "ProgressiveJpeg.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_hw_support
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
