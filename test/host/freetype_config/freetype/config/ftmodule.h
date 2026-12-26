/*
 * FreeType modules for the PC build of components/text_font (build_epub.cmd).
 * Found before FreeType's own include/freetype/config/ftmodule.h, which
 * lists every module. TrueType and CFF (OTF) outlines, the 'sfnt' tables,
 * the smooth (8-bit) rasteriser, and what CFF needs.
 */
FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )

/* EOF */
