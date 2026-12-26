# The decoder part of libwebp v1.6.0 (BSD-3-Clause, see COPYING and PATENTS),
# as ComInkOS builds it (lib/WebP/library.json): only the files of upstream's
# libwebpdecoder, without the architecture-specific DSP files (SSE, NEON,
# MIPS: none apply to RISC-V). The ComInkOS gray-decode hooks
# (patches/0001-gray-decode-hooks.patch) are already applied to src/dec.
# WEBP_USE_THREAD is not defined: page_image installs its own FreeRTOS worker
# (PageImageWebp.cpp). See UPSTREAM.md.
idf_component_register(
    SRCS
        "src/dec/alpha_dec.c"
        "src/dec/buffer_dec.c"
        "src/dec/frame_dec.c"
        "src/dec/idec_dec.c"
        "src/dec/io_dec.c"
        "src/dec/quant_dec.c"
        "src/dec/tree_dec.c"
        "src/dec/vp8_dec.c"
        "src/dec/vp8l_dec.c"
        "src/dec/webp_dec.c"
        "src/dsp/alpha_processing.c"
        "src/dsp/cpu.c"
        "src/dsp/dec.c"
        "src/dsp/dec_clip_tables.c"
        "src/dsp/filters.c"
        "src/dsp/lossless.c"
        "src/dsp/rescaler.c"
        "src/dsp/upsampling.c"
        "src/dsp/yuv.c"
        "src/utils/bit_reader_utils.c"
        "src/utils/color_cache_utils.c"
        "src/utils/filters_utils.c"
        "src/utils/huffman_utils.c"
        "src/utils/palette.c"
        "src/utils/quant_levels_dec_utils.c"
        "src/utils/random_utils.c"
        "src/utils/rescaler_utils.c"
        "src/utils/thread_utils.c"
        "src/utils/utils.c"
    # "." for the internal headers page_image uses ("src/dec/vp8i_dec.h"),
    # "src" for libwebp's own includes ("src/..." resolve from "."; "webp/..." from "src").
    INCLUDE_DIRS "." "src"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-unused-function)
