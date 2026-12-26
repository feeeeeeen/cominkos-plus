# bitbank2/PNGdec 1.1.6 (see UPSTREAM.md). The ESP32-S3 SIMD assembly is
# not built.
idf_component_register(
    SRCS
        "src/PNGdec.cpp"
        "src/adler32.c"
        "src/crc32.c"
        "src/infback.c"
        "src/inffast.c"
        "src/inflate.c"
        "src/inftrees.c"
        "src/zutil.c"
    INCLUDE_DIRS "src"
)
# Two rows of a 4096 px wide RGBA PNG, (4096*4+1)*2+32, as in ComInkOS.
# Public: the PNG object's size depends on it, so users must agree.
target_compile_definitions(${COMPONENT_LIB} PUBLIC PNG_MAX_BUFFERED_PIXELS=32802)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-unused-but-set-variable
    -Wno-unused-variable
    -Wno-unused-function
    -Wno-implicit-fallthrough
    -Wno-deprecated-declarations
    -Wno-sign-compare
)
