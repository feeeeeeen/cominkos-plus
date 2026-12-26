# Page image pipeline from ComInkOS lib/PageImage (see UPSTREAM.md):
# decode (JPEG / progressive JPEG / PNG / WebP) to 8-bit gray, resize, tone curve,
# quantize. WebP through components/libwebp. Thumbnails (writeThumbBmp) are
# not ported: the bookshelf makes its own (main/shelf/thumbs).
idf_component_register(
    SRCS "PageImage.cpp" "PageImageWebp.cpp"
    INCLUDE_DIRS "."
    REQUIRES jpegdec pngdec progressive_jpeg
    PRIV_REQUIRES esp_timer heap libwebp simd
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
