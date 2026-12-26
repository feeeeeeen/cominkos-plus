# Fonts for the EPUB layout: the OpenType 'vert' table reader (vert_table)
# and the FreeType font (ft_font: the SD card's TTF read through a cache of
# 4 KB blocks, PSRAM first, glyphs kept up to a limit). FreeType comes from
# the espressif/freetype component (idf_component.yml here, FTL chosen;
# UPSTREAM.md), built with -O2 and jump tables in main/CMakeLists.txt as the
# FreeType test build measured it (docs/epub-ja.md).
idf_component_register(
    SRCS "vert_table.cc" "ft_font.cc" "font_catalog.cc"
    INCLUDE_DIRS "."
    REQUIRES epub espressif__freetype
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
