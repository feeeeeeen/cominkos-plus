# Built-in UI font, rasterised at build time by gen_ui_font.py into the build
# directory: 2-bit coverage, each glyph cropped to its ink (it may be wider
# than the cell), an advance per glyph (the font's own, at the drawn size).
#
# - Large (UI_FONT_LARGE_CELL, 32 px line), regular and bold: fixed UI text
#   only. The characters are collected from the string literals of main/
#   and of a few files outside it (UI_FONT_COLLECT_DIRS; log and check
#   macros left out), plus ASCII, Latin-1, general
#   punctuation, arrows and shapes. About 470 glyphs, about 60 KB each.
#   Rebuilt when a source under main/ changes (run `idf.py --preview
#   reconfigure` after adding a file). A character it lacks is drawn from
#   the small size (ui_font.cc logs it once).
# - Small (UI_FONT_SMALL_CELL, 24 px line), regular: the full set (ASCII,
#   Latin-1, kana, symbols, JIS X 0208 Level 1 and 2 kanji), about 7,000
#   glyphs, about 720 KB. For text from the SD card (titles, folder names)
#   and notes.
#
# The point size is the largest whose ink of the common characters (ASCII
# with its descenders, kana, kanji), in regular and in bold, fits the line;
# the large regular and bold share that size and baseline. Characters
# UI_FONT_TTF lacks (some shapes such as ▶) come from UI_FONT_FALLBACK_TTF
# at the same size; characters in neither (the half-width Hangul, for one)
# are left out.
#
# Fonts (SIL OFL 1.1, licenses in source/): LINE Seed JP (LY Corporation,
# App TTF, Regular and Bold) and BIZ UDGothic (fallback).
idf_component_register(
    SRCS "ui_font.cc"
    INCLUDE_DIRS "."
    PRIV_REQUIRES log
)

set(UI_FONT_TTF "${COMPONENT_DIR}/source/LINESeedJP_A_TTF_Rg.ttf")
set(UI_FONT_BOLD_TTF "${COMPONENT_DIR}/source/LINESeedJP_A_TTF_Bd.ttf")
set(UI_FONT_FALLBACK_TTF "${COMPONENT_DIR}/source/BIZUDGothic-Regular.ttf")
set(UI_FONT_LARGE_CELL 32)
set(UI_FONT_SMALL_CELL 24)
idf_build_get_property(_project_dir PROJECT_DIR)
# main/, and the files outside it whose literals are drawn on the screen in
# the large size (the EPUB reader's text settings: field and value names;
# the font family labels). Only those files, not their components: the line
# breaking tables of components/epub would grow the large font.
# test/host/epub_ui_test.cpp checks the EPUB screens' text is all in it.
set(UI_FONT_COLLECT_DIRS "${_project_dir}/main"
    "${_project_dir}/components/epub/text_settings.cc"
    "${_project_dir}/components/text_font/font_catalog.cc")
# Not collected: the ghosting investigation screen (CIP_GHOST builds) and the
# audio test screen (CIP_AUDIOTEST builds) draw in the small size only, and
# their text would grow the large font of every build.
set(UI_FONT_COLLECT_EXCLUDE "${_project_dir}/main/app/ghost_test.cc"
    "${_project_dir}/main/app/audio_test.cc")

set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/gen")
idf_build_get_property(_python PYTHON)
set(_gen "${COMPONENT_DIR}/gen_ui_font.py")
set(_fonts "${UI_FONT_TTF}" "${UI_FONT_BOLD_TTF}" "${UI_FONT_FALLBACK_TTF}")

set(_collect_sources "")
foreach(_dir IN LISTS UI_FONT_COLLECT_DIRS)
    if(IS_DIRECTORY "${_dir}")
        file(GLOB_RECURSE _found
            "${_dir}/*.c" "${_dir}/*.cc" "${_dir}/*.cpp" "${_dir}/*.h" "${_dir}/*.hpp" "${_dir}/*.inc")
        list(APPEND _collect_sources ${_found})
    else()
        list(APPEND _collect_sources "${_dir}")
    endif()
endforeach()

add_custom_command(
    OUTPUT "${_gen_dir}/ui_font_large.cc"
    COMMAND "${_python}" "${_gen}" --ttf "${UI_FONT_TTF}" --fit-ttf "${UI_FONT_TTF}" "${UI_FONT_BOLD_TTF}"
            --fallback-ttf "${UI_FONT_FALLBACK_TTF}" --cell ${UI_FONT_LARGE_CELL} --name large --out-dir "${_gen_dir}"
            --collect ${UI_FONT_COLLECT_DIRS} --exclude ${UI_FONT_COLLECT_EXCLUDE}
    DEPENDS "${_gen}" ${_fonts} ${_collect_sources}
    VERBATIM
)
add_custom_command(
    OUTPUT "${_gen_dir}/ui_font_largeBold.cc"
    COMMAND "${_python}" "${_gen}" --ttf "${UI_FONT_BOLD_TTF}" --fit-ttf "${UI_FONT_TTF}" "${UI_FONT_BOLD_TTF}"
            --fallback-ttf "${UI_FONT_FALLBACK_TTF}"
            --cell ${UI_FONT_LARGE_CELL} --name largeBold --out-dir "${_gen_dir}"
            --collect ${UI_FONT_COLLECT_DIRS} --exclude ${UI_FONT_COLLECT_EXCLUDE}
    DEPENDS "${_gen}" ${_fonts} ${_collect_sources}
    VERBATIM
)
add_custom_command(
    OUTPUT "${_gen_dir}/ui_font_small.cc"
    COMMAND "${_python}" "${_gen}" --ttf "${UI_FONT_TTF}" --fallback-ttf "${UI_FONT_FALLBACK_TTF}"
            --cell ${UI_FONT_SMALL_CELL} --name small --out-dir "${_gen_dir}"
    DEPENDS "${_gen}" ${_fonts}
    VERBATIM
)
target_sources(${COMPONENT_LIB} PRIVATE
    "${_gen_dir}/ui_font_large.cc" "${_gen_dir}/ui_font_largeBold.cc" "${_gen_dir}/ui_font_small.cc")
