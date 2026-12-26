# richgel999/miniz 11.0.2 (amalgamated), from PaperS3BookReader.
# ESP-IDF's esp_rom ships a stripped-down miniz.h, so this copy lives under
# include/local/ and is included as "local/miniz.h".
idf_component_register(
    SRCS "miniz.c"
    INCLUDE_DIRS "include"
)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-unused-function
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-type-limits
)

# The ESP32-S31 ROM has an older miniz, and esp32s31.rom.ld assigns these
# symbols to ROM addresses. A linker-script assignment wins over the object
# file, so mz_zip_* ended up calling the ROM tinfl_decompress with this
# version's (different) decompressor struct, which overran it and corrupted
# the stack. Rename this copy's versions of the ROM symbols. Public, so
# every user of local/miniz.h sees the same names.
set(_rom_miniz_symbols
    mz_adler32 mz_free
    tdefl_compress tdefl_compress_buffer tdefl_compress_mem_to_heap
    tdefl_compress_mem_to_mem tdefl_compress_mem_to_output tdefl_get_adler32
    tdefl_get_prev_return_status tdefl_init
    tdefl_write_image_to_png_file_in_memory tdefl_write_image_to_png_file_in_memory_ex
    tinfl_decompress tinfl_decompress_mem_to_callback tinfl_decompress_mem_to_heap
    tinfl_decompress_mem_to_mem
)
foreach(_sym ${_rom_miniz_symbols})
    target_compile_definitions(${COMPONENT_LIB} PUBLIC "${_sym}=cip_${_sym}")
endforeach()
