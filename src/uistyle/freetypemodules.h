// The FreeType modules built into the tools, in place of FreeType's own list (include/freetype/config/ftmodule.h), which builds every
// format. build.cpp points FT_CONFIG_MODULES_H here and compiles the same modules' sources. The tools' fonts are TrueType, so FreeType needs
// the SFNT container, the TrueType driver, the PostScript glyph names the TrueType driver uses, the auto-hinter for light hinting, and the
// anti-aliasing rasterizer. FreeType includes this file more than once, with FT_USE_MODULE defined differently, so it has no include guard.

FT_USE_MODULE(FT_Module_Class, autofit_module_class)
FT_USE_MODULE(FT_Driver_ClassRec, tt_driver_class)
FT_USE_MODULE(FT_Module_Class, psnames_module_class)
FT_USE_MODULE(FT_Module_Class, sfnt_module_class)
FT_USE_MODULE(FT_Renderer_Class, ft_smooth_renderer_class)
