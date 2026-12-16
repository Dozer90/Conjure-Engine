// FreeType's module list for conjure_freetype (docs/design/19_ui_system.md 12.1.6): TrueType and CFF outlines with
// the PostScript helpers CFF needs, the auto-hinter (light hinting), the anti-aliasing renderer and the SDF
// renderers. third_party/CMakeLists.txt names this file as FT_CONFIG_MODULES_H and compiles exactly these modules.
// FreeType includes it twice, each time with its own FT_USE_MODULE definition: a list, not a header, so it has
// no include guard.

FT_USE_MODULE( FT_Module_Class, autofit_module_class )
FT_USE_MODULE( FT_Driver_ClassRec, tt_driver_class )
FT_USE_MODULE( FT_Driver_ClassRec, cff_driver_class )
FT_USE_MODULE( FT_Module_Class, psaux_module_class )
FT_USE_MODULE( FT_Module_Class, psnames_module_class )
FT_USE_MODULE( FT_Module_Class, pshinter_module_class )
FT_USE_MODULE( FT_Module_Class, sfnt_module_class )
FT_USE_MODULE( FT_Renderer_Class, ft_smooth_renderer_class )
FT_USE_MODULE( FT_Renderer_Class, ft_sdf_renderer_class )
FT_USE_MODULE( FT_Renderer_Class, ft_bitmap_sdf_renderer_class )
