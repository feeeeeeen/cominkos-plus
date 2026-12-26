# bitbank2/JPEGDEC at 86282979 with the ComInkOS progressive-decode patches
# (see UPSTREAM.md). The ESP32-S3 SIMD assembly is not built: the S31 is
# RISC-V and the C path is used.
idf_component_register(
    SRCS "src/JPEGDEC.cpp"
    INCLUDE_DIRS "src"
)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-unused-but-set-variable
    -Wno-unused-variable
    -Wno-implicit-fallthrough
    -Wno-deprecated-declarations
)
