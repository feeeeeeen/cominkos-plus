# expat 2.7.3 (MIT, COPYING), as vendored by crosspoint-jp (lib/expat, e38baec):
# its xmlparse.c comments out the "no entropy source" #error (UPSTREAM.md).
# Used by components/epub for the EPUB's XML (container, OPF, XHTML).
# Linked through components/epub (stage E2).
idf_component_register(
    SRCS "xmlparse.c" "xmlrole.c" "xmltok.c"
    INCLUDE_DIRS "."
)
# As crosspoint-jp builds it: no general entities (the HTML ones are expanded
# before parsing, epub/xml_walk.cc), 1 KB of context.
target_compile_definitions(${COMPONENT_LIB} PRIVATE XML_POOR_ENTROPY=1 XML_GE=0 XML_CONTEXT_BYTES=1024)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -Wno-unused-function
    -Wno-implicit-fallthrough
    -Wno-comment  # crosspoint-jp's // comment over the multi-line #error
    -Wno-missing-field-initializers
)
