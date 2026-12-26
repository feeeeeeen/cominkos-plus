# EPUB reading and Japanese layout (vertical text, ruby, kinsoku):
# docs/epub-ja.md. Parts adapted from crosspoint-jp (MIT,
# LICENSE-crosspoint-jp; UPSTREAM.md lists them). Fonts come through
# text_font.h (components/text_font implements it with FreeType).
# Used by main/viewer/epub_view (stage E2); tested on the PC (test/host).
idf_component_register(
    SRCS "book.cc" "chapter.cc" "css.cc" "frame.cc" "page_draw.cc" "book_position.cc" "layout.cc" "memory.cc" "paragraph.cc" "position.cc" "text_settings.cc" "text_font.cc" "xml_walk.cc"
    INCLUDE_DIRS "."
    REQUIRES expat miniz
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
