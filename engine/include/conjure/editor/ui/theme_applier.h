#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/theme.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The theme applier (docs/design/04_editor.md D18, 3.15): what a theme looks like in the editor. A theme names
// roles, not widgets; the widget kit turns them into tokens and the ImGui style (04b 3.16.2, 3.16.7), and this applier
// keeps the editor showing the right theme:
//
// - theme_applier keeps one ImGui context showing the theme the editor shows (the active theme, or the Theme editor's
//   working copy while it previews one): the colours and metrics at once (and again when editor_ui_scale() changes),
//   inside or outside a frame, through the kit context it is attached to (kit_context::apply_theme, which also
//   resolves the kit's tokens at the UI scale while the global style keeps the theme's own scale) or, without one,
//   apply_theme_style() in kit::DEFAULT_STOCK_STYLE (the canary in Debug builds); the fonts only outside a frame (the
//   atlas is locked inside one) and in a texture the GPU takes (editor_max_texture_size), after which the renderer's
//   ImGui backend uploads the new atlas; and the renderer's back-buffer clear in the theme's panel colour.
//   editor_layer owns one, next to its kit context.
// - apply_theme_style() is the kit's stock style (kit::apply_stock_style); in the COMPAT look it is the style a legacy
//   module panel's stock widgets are drawn with (docs/design/04b_editor_widget_kit.md 3.16.9). ImGui draws every label
//   in one Text colour and picks a widget's background from its state inside the widget, so the hover, held and
//   selected backgrounds are mixes towards accentSoft that keep text readable (readable_mix), and a row's hovered and
//   held steps stay visibly apart as the kit's do (kit::derive_state_steps); stock hints (TextDisabled: a shortcut, a
//   placeholder) take the kit's hint colour, faint.
// - apply_gizmo_style() colours ImGuizmo from the roles and the kit's fixed axis colours (its style is process-global).
//
// The chrome fills and the play-mode border are the kit's (kit::paint_theme_fill, kit::picture). The scene itself is
// never themed: the viewport backdrop shows only where the scene draws nothing. Main thread only; nothing here includes
// ImGui.

struct ImGuiContext;
struct ImGuiStyle;

namespace conjure::editor::kit {
    class kit_context;
    class typography;
    enum class stock_style : u8;
}

namespace conjure::editor::ui {

    /*-----------------------------------------------------------------------*/
    // Applying a theme

    /// <summary>
    /// Replaces 'style' with the theme's style at 100 % UI scale (kit::apply_stock_style), the stock widgets'
    /// colours in 'stockStyle': COMPAT, the look a legacy module panel's stock widgets take, or
    /// kit::DEFAULT_STOCK_STYLE as a kit context writes it (the canary in Debug builds). Nothing of the old style
    /// survives, so the result depends on the theme and the stock style alone.
    /// </summary>
    CONJURE_API void apply_theme_style(const theme &value, ImGuiStyle &style, kit::stock_style stockStyle);

    /// <summary>
    /// The role the gizmo highlights its active handle with.
    /// </summary>
    enum class gizmo_highlight : u8 {
        ACCENT = 0,     // editing
        PLAY,           // playing or paused, and some dragged entity has no entity pin of its own: stopping keeps
                        // only what its field, component or ancestor pins cover
        PERSIST         // playing or paused and every dragged entity has an entity pin of its own: stopping keeps the
                        // drag
    };

    /// <summary>
    /// Colours ImGuizmo from the roles: the hovered and dragged handle and the rotation in progress in the highlight's
    /// role (accent, play or persist), the idle lines in muted and faint, the labels in strong over a line2 shadow. The
    /// axes and their planes take the kit's fixed axis colours (X #ef5b4f, Y #4fcf6a, Z #4c8dff, 04b 3.16.2), the
    /// planes keeping ImGuizmo's own opacity. ImGuizmo has one style per process, so this sets it for every gizmo; the
    /// gizmo controller calls it before each draw, then sets the axes and planes from the kit's axis tokens and, in an
    /// edit, the hovered or dragged axis handle in its own axis's gizmo_hover_colour (gizmo_controller.h; only the
    /// centre handles, and every handle in play, keep the highlight's role).
    /// </summary>
    CONJURE_API void apply_gizmo_style(const theme_colours &roles, gizmo_highlight highlight);

    /// <summary>
    /// The theme's panel colour as the renderer's back-buffer clear takes it: display-referred sRGB in 0 to 1.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec4 back_buffer_colour(const theme &value) noexcept;

    /*-----------------------------------------------------------------------*/
    // The UI scale

    /// <summary>
    /// What the kit's sizes are scaled by besides the theme's fonts.size (04b 3.16.2): editor_ui_scale_for the user's
    /// uiScale (percent, editor_user_settings), the OS UI scale of the monitor under the window's centre
    /// (engine::monitor_ui_scale, platform::monitor_info::contentScale) and the window's framebuffer scale
    /// (editor_rasterizer_density). The window's own content_scale() is not the OS UI scale: it is the framebuffer to
    /// window ratio (1 on Windows and X11). Read again every time, so a window dragged to a monitor with another scale
    /// is followed in the next frame (Windows raises no event for it). Without a window (headless) both scales are 1.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 editor_ui_scale(const editor_context &context) noexcept;

    /// <summary>
    /// The UI scale editor_ui_scale reports for these inputs: uiScalePercent (clamped to MIN_UI_SCALE to MAX_UI_SCALE)
    /// / 100 times monitorScale over rasterizerDensity. ImGui works in window coordinates, so a display whose
    /// framebuffer is larger than its window (a macOS Retina screen, a scaled Wayland output: an OS scale of 2 and a
    /// density of 2) is served by a finer raster rather than larger sizes, while a Windows or X11 display at 150 %
    /// (an OS scale of 1.5, a density of 1) has window coordinates in pixels and scales the sizes by 1.5. A scale or
    /// density that is not a positive finite number counts as 1. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 editor_ui_scale_for(
      u32 uiScalePercent,
      f32 monitorScale,
      f32 rasterizerDensity
    ) noexcept;

    /// <summary>
    /// The window's framebuffer scale (framebuffer width over window width; 1 without a window or a size): how much
    /// finer the typography rasterises its glyphs.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 editor_rasterizer_density(const editor_context &context) noexcept;

    /// <summary>
    /// The largest texture side the GPU the editor renders with takes: its RHI device's maxTextureDimension2d
    /// (engine_context().device), or 16384, the RHI's default, without a device (headless, rendering off). The font
    /// atlas never exceeds it: a texture the GPU refuses would leave the editor without text.
    /// </summary>
    [[nodiscard]] CONJURE_API u32 editor_max_texture_size(const editor_context &context) noexcept;

    /*-----------------------------------------------------------------------*/
    // The applier

    /// <summary>
    /// Keeps the current ImGui context showing the theme the editor shows. apply_style() is cheap when nothing changed
    /// and may run inside a frame (editor_layer calls it before the workspace draws); load_fonts() rebuilds the font
    /// atlas and must run outside one (editor_layer calls it when it attaches and at the end of every frame).
    /// </summary>
    class CONJURE_API theme_applier final {
        private:
            std::optional<theme> mPreview = std::nullopt;               // the Theme editor's working copy
            std::vector<std::filesystem::path> mFontFolders = {};       // set_font_folders(); empty: the defaults
            theme_fonts mRequestedFonts = {};                           // the shown theme's fonts at the last load
            theme_fonts mLoadedFonts = {};                              // what the last load put into the atlas
            kit::typography *mTypography = nullptr;                     // set_typography(); else the kit's or own
            std::unique_ptr<kit::typography> mOwnTypography{};          // without a typography from elsewhere
            const kit::typography *mLoadedTypography = nullptr;         // the typography of the last load
            f32 mRequestedScale = 1.0f;                                 // editor_ui_scale() at the last load
            f32 mRequestedDensity = 1.0f;                               // editor_rasterizer_density() at the last load
            u32 mRequestedTextureLimit = 0;                             // font_texture_limit() at the last load
            u32 mFontTextureCap = 0;                                    // set_font_texture_cap(); 0: none
            f32 mAppliedScale = 1.0f;                                   // editor_ui_scale() at the last apply_style
            ImGuiContext *mContext = nullptr;                          // the context the theme was applied to
            kit::kit_context *mKit = nullptr;                           // attach_kit(); nullptr: apply_theme_style
            u64 mAppliedRevision = 0;                                   // theme_library::revision() at that time
            u64 mPreviewChanges = 0;                                    // counts set_preview / clear_preview
            u64 mAppliedPreviewChanges = 0;
            u32 mContextHook = 0;                                       // the shutdown hook on mContext
            u32 mStyleApplications = 0;
            u32 mFontLoads = 0;
            u64 mUploadedGlyphs = 0;                                    // typography::texture_revision() at the last
                                                                        // upload the renderer was told of
            bool mStyleDue = true;
            bool mFontsLoaded = false;                                  // mLoadedFonts is in mContext's atlas
            bool mFontsRequested = false;                               // reload_fonts(): load the fonts again

            friend struct theme_applier_bridge;

        public:
            theme_applier();

            /// <summary>
            /// Lets go of the ImGui context it watches (its shutdown hook), if that context still exists.
            /// </summary>
            ~theme_applier();

            theme_applier(const theme_applier &) = delete;
            theme_applier &operator=(const theme_applier &) = delete;
            theme_applier(theme_applier &&) = delete;
            theme_applier &operator=(theme_applier &&) = delete;

        public:
            /// <summary>
            /// The theme the editor shows: the preview while there is one, otherwise the library's active theme.
            /// </summary>
            [[nodiscard]] const theme &shown(const editor_context &context) const noexcept;

            /// <summary>
            /// Shows 'value' on the whole editor instead of the active theme (the Theme editor's live preview) from
            /// the next apply_style() and load_fonts() on. The caller passes a theme that passes validate_theme.
            /// </summary>
            void set_preview(theme value);

            /// <summary>
            /// Ends the preview: the active theme shows again from the next apply_style() and load_fonts() on.
            /// </summary>
            void clear_preview() noexcept;

            [[nodiscard]] bool previewing() const noexcept {
                return mPreview.has_value();
            }

            [[nodiscard]] const std::optional<theme> &preview() const noexcept {
                return mPreview;
            }

            /// <summary>
            /// Styles through a kit context (kit_context::apply_theme, which also resolves the kit's tokens) instead of
            /// apply_theme_style; nullptr detaches. The style is applied again at the next apply_style(). The context
            /// must outlive the attachment.
            /// </summary>
            void attach_kit(kit::kit_context *kit) noexcept;

            [[nodiscard]] kit::kit_context *kit() const noexcept {
                return mKit;
            }

            /// <summary>
            /// Applies the shown theme's colours and metrics again at the next apply_style(), whether or not anything
            /// seems to have changed (editor_ui_host::request_theme_refresh). Fonts follow only when they differ.
            /// </summary>
            void request_refresh() noexcept;

            /// <summary>
            /// Loads the fonts again at the next load_fonts() even when the theme's fonts did not change: a font file
            /// was installed or replaced (the Theme editor's Reload fonts).
            /// </summary>
            void reload_fonts() noexcept;

            /// <summary>
            /// When the shown theme may have changed (a refresh request, a new library revision, a preview set or
            /// ended, another ImGui context than last time, another kit context attached) or editor_ui_scale() is not
            /// the one it last applied (the uiScale setting changed, or the window moved to a display with another
            /// content scale), writes it into the current context's style (through the attached kit context, whose
            /// tokens take editor_ui_scale(), otherwise apply_theme_style), ImGuizmo's (apply_gizmo_style, ACCENT)
            /// and, when the editor has a renderer, the renderer's back-buffer clear (back_buffer_colour). True when it
            /// applied; false without an ImGui context or when nothing changed. The typography follows the new scale
            /// at the next load_fonts().
            /// </summary>
            bool apply_style(editor_context &context);

            /// <summary>
            /// True when the current context's atlas does not hold the shown theme's fonts (another context, other
            /// families or size, another UI scale or framebuffer scale, another texture limit, another typography,
            /// reload_fonts()) and no ImGui frame is open.
            /// </summary>
            [[nodiscard]] bool fonts_due(const editor_context &context) const noexcept;

            /// <summary>
            /// When fonts_due(), rebuilds the current context's font atlas for the shown theme from the font folders
            /// (see font_folders) through the typography (kit::typography::try_rebuild at editor_ui_scale(),
            /// editor_rasterizer_density() and font_texture_limit()) and tells the renderer's ImGui backend to upload
            /// it. A family that has no usable file falls back as resolve_theme_fonts says (one WARN naming the
            /// replacements); with no usable file at all the atlas holds ImGui's built-in font, so the UI never goes
            /// blank; an atlas past the texture limit gives way (the code ligatures, then the raster density) until it
            /// fits. True when it rebuilt the atlas. It also calls ready_glyphs(), whether or not it did.
            /// </summary>
            bool load_fonts(editor_context &context);

            /// <summary>
            /// Between two frames, readies the font texture for the characters the next frame may show for the first
            /// time (kit::typography::make_room), and gives the stock widgets' fonts theirs while a legacy module
            /// panel is registered, whose texts the kit does not draw (kit::typography::add_stock_characters). Cheap
            /// when there is nothing to do; nothing inside a frame or before the first load_fonts().
            /// </summary>
            void ready_glyphs(editor_context &context);

            /// <summary>
            /// Tells the renderer's ImGui backend to upload the font texture when the texts of this frame added glyphs
            /// to it: after the last text of the frame is drawn, before the renderer draws it (editor_layer::on_imgui),
            /// so a character shows in the frame that first uses it. True when it changed since the last upload.
            /// </summary>
            bool upload_glyphs(editor_context &context);

            /// <summary>
            /// The largest side the font atlas's texture may have: editor_max_texture_size(), lowered to the cap when
            /// one is set.
            /// </summary>
            [[nodiscard]] u32 font_texture_limit(const editor_context &context) const noexcept;

            /// <summary>
            /// Caps the font atlas's texture below the GPU's own limit (tests, an embedder that saves memory); 0
            /// removes the cap. It never raises the limit past the GPU's. Fonts load again at the next load_fonts()
            /// when the limit changes. A cap below 512 cannot be met: ImGui's narrowest atlas is 512 wide, so the
            /// typography falls back to ImGui's built-in font in a 512-wide texture (kit::typography::try_rebuild).
            /// </summary>
            void set_font_texture_cap(u32 cap) noexcept {
                mFontTextureCap = cap;
            }

            /// <summary>
            /// The cap set_font_texture_cap() set; 0 when there is none.
            /// </summary>
            [[nodiscard]] u32 font_texture_cap() const noexcept {
                return mFontTextureCap;
            }

            /// <summary>
            /// The typography load_fonts() bakes into instead of the attached kit context's (kit_context::type());
            /// nullptr goes back to that one, or to one of the applier's own without a kit context (tests, a workspace
            /// drawn alone). Fonts load again at the next load_fonts(). The typography must outlive its use.
            /// </summary>
            void set_typography(kit::typography *typography) noexcept;

            /// <summary>
            /// The typography in use: set_typography's, else the attached kit context's, else the applier's own.
            /// </summary>
            [[nodiscard]] kit::typography &typography();

            /// <summary>
            /// The folders searched for font files, in order: set_font_folders() when given, otherwise
            /// '<user configuration folder>/fonts' (when the editor has one) and '<executable folder>/fonts'.
            /// </summary>
            [[nodiscard]] std::vector<std::filesystem::path> font_folders(const editor_context &context) const;

            /// <summary>
            /// Replaces the default font folders (tests, embedders); an empty list restores them. Fonts load again at
            /// the next load_fonts().
            /// </summary>
            void set_font_folders(std::vector<std::filesystem::path> folders);

            /// <summary>
            /// The fonts the last load_fonts() put into the atlas (families as resolved, "" for ImGui's built-in font).
            /// </summary>
            [[nodiscard]] const theme_fonts &loaded_fonts() const noexcept {
                return mLoadedFonts;
            }

            [[nodiscard]] u32 style_applications() const noexcept {
                return mStyleApplications;
            }

            [[nodiscard]] u32 font_loads() const noexcept {
                return mFontLoads;
            }

            /// <summary>
            /// Forgets the context it applied to (removing its shutdown hook while that context exists): the next
            /// apply_style() and load_fonts() apply everything again.
            /// </summary>
            void release() noexcept;

        private:
            [[nodiscard]] kit::typography *attached_typography() const noexcept;
            void track_current_context();
    };
}
