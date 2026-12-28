#include "conjure/editor/ui/theme_applier.h"

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/tokens.h"

#include "editor/kit/text/font_loader.h"
#include "editor/kit/typography.h"

#include "conjure/editor/editor_module_consumer.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/user_settings.h"

#include "conjure/engine/application.h"
#include "conjure/engine/game_screen.h"
#include "conjure/platform/window.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/device.h"
#endif

// ImGuizmo.h names ImGui's types without including imgui.h: imgui.h comes first.
#include <imgui.h>
#include <ImGuizmo.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        /*-------------------------------------------------------------------*/
        // Colour helpers

        [[nodiscard]] u8 to_channel(f32 value) noexcept {
            if (!(value > 0.0f)) {
                return 0;
            }
            return static_cast<u8>(std::lround(std::min(value, 255.0f)));
        }

        [[nodiscard]] theme_colour scaled_alpha(theme_colour colour, f32 alpha) noexcept {
            colour.a = to_channel(static_cast<f32>(colour.a) * std::clamp(alpha, 0.0f, 1.0f));
            return colour;
        }

        /// <summary>
        /// A theme colour as the float colour ImGui's and ImGuizmo's styles hold.
        /// </summary>
        [[nodiscard]] ImVec4 to_imvec4(const theme_colour &colour) noexcept {
            return ImVec4(
              static_cast<f32>(colour.r) / 255.0f,
              static_cast<f32>(colour.g) / 255.0f,
              static_cast<f32>(colour.b) / 255.0f,
              static_cast<f32>(colour.a) / 255.0f
            );
        }

        [[nodiscard]] ImVec4 gizmo_colour(const theme_colour &colour, f32 alpha = 1.0f) noexcept {
            return to_imvec4(scaled_alpha(colour, alpha));
        }

        /// <summary>
        /// Tells the renderer's ImGui backend, if there is one, that the font atlas's pixels changed. ImGui 1.91 has no
        /// texture protocol: a changed atlas of the same size may lie at the same address.
        /// </summary>
        void invalidate_font_texture(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            renderer::renderer *instance = context.renderer();
            if (instance != nullptr && instance->imgui() != nullptr) {
                instance->imgui()->invalidate_font_atlas();
            }
#else
            (void) context;
#endif
        }
    }

    /// <summary>
    /// The ImGui context shutdown hook: the context the applier watched is gone, with its hooks.
    /// </summary>
    struct theme_applier_bridge {
        static void context_shutdown(ImGuiContext *context, ImGuiContextHook *hook) {
            (void) context;
            theme_applier *applier = static_cast<theme_applier *>(hook->UserData);
            applier->mContext = nullptr;
            applier->mContextHook = 0;
            applier->mStyleDue = true;
            applier->mFontsLoaded = false;
            // The fonts lived in that context's atlas, and a later context may reuse its addresses.
            if (kit::typography *attached = applier->attached_typography(); attached != nullptr) {
                attached->release();
            }
            if (applier->mOwnTypography != nullptr) {
                applier->mOwnTypography->release();
            }
            applier->mLoadedTypography = nullptr;
        }
    };

    /*===========================================================================*/
    /*===========================================================================*/
    // Mapping

    void apply_theme_style(const theme &value, ImGuiStyle &style, kit::stock_style stockStyle) {
        kit::apply_stock_style(value, 1.0f, stockStyle, style);
    }

    void apply_gizmo_style(const theme_colours &roles, gizmo_highlight highlight) {
        const theme_colour *active = &roles.accent;
        if (highlight == gizmo_highlight::PLAY) {
            active = &roles.play;
        } else if (highlight == gizmo_highlight::PERSIST) {
            active = &roles.persist;
        }
        ImGuizmo::Style &style = ImGuizmo::GetStyle();
        // The axes take the kit's fixed axis colours (04b 3.16.2); the planes keep ImGuizmo's own opacity.
        const ImGuizmo::Style defaults = ImGuizmo::Style();
        const std::array<std::pair<ImGuizmo::COLOR, theme_colour>, 3> axes = {{
            {ImGuizmo::DIRECTION_X, kit::AXIS_X_COLOUR},
            {ImGuizmo::DIRECTION_Y, kit::AXIS_Y_COLOUR},
            {ImGuizmo::DIRECTION_Z, kit::AXIS_Z_COLOUR},
        }};
        const std::array<ImGuizmo::COLOR, 3> planes = {ImGuizmo::PLANE_X, ImGuizmo::PLANE_Y, ImGuizmo::PLANE_Z};
        for (usize index = 0; index < axes.size(); ++index) {
            style.Colors[axes[index].first] = gizmo_colour(axes[index].second);
            ImVec4 plane = gizmo_colour(axes[index].second);
            plane.w = defaults.Colors[planes[index]].w;
            style.Colors[planes[index]] = plane;
        }
        style.Colors[ImGuizmo::SELECTION] = gizmo_colour(*active);
        style.Colors[ImGuizmo::INACTIVE] = gizmo_colour(roles.muted, 0.6f);
        style.Colors[ImGuizmo::TRANSLATION_LINE] = gizmo_colour(roles.muted, 0.67f);
        style.Colors[ImGuizmo::SCALE_LINE] = gizmo_colour(roles.faint);
        style.Colors[ImGuizmo::ROTATION_USING_BORDER] = gizmo_colour(*active);
        style.Colors[ImGuizmo::ROTATION_USING_FILL] = gizmo_colour(*active, 0.5f);
        style.Colors[ImGuizmo::HATCHED_AXIS_LINES] = gizmo_colour(roles.line2, 0.5f);
        style.Colors[ImGuizmo::TEXT] = gizmo_colour(roles.strong);
        style.Colors[ImGuizmo::TEXT_SHADOW] = gizmo_colour(roles.line2);
    }

    math::vec4 back_buffer_colour(const theme &value) noexcept {
        const theme_colour &panel = value.colours.panel;
        return math::vec4(
          static_cast<f32>(panel.r) / 255.0f,
          static_cast<f32>(panel.g) / 255.0f,
          static_cast<f32>(panel.b) / 255.0f,
          static_cast<f32>(panel.a) / 255.0f
        );
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The UI scale

    f32 editor_rasterizer_density(const editor_context &context) noexcept {
        const platform::window *window = context.engine_context().window;
        if (window == nullptr) {
            return 1.0f;
        }
        const math::uvec2 logical = window->window_size();
        const math::uvec2 framebuffer = window->framebuffer_size();
        if (logical.x == 0 || framebuffer.x == 0) {
            return 1.0f;
        }
        const f32 density = static_cast<f32>(framebuffer.x) / static_cast<f32>(logical.x);
        return std::isfinite(density) && density > 0.0f ? density : 1.0f;
    }

    f32 editor_ui_scale(const editor_context &context) noexcept {
        // The OS UI scale is the monitor's (code sweep F015): window::content_scale() is the framebuffer to window
        // ratio, which the density already is. The monitor under the window's centre, as the game screen picks it.
        f32 monitorScale = 1.0f;
        if (const platform::window *window = context.engine_context().window; window != nullptr) {
            const math::ivec2 centre = window->position() + math::ivec2(window->window_size() / 2u);
            monitorScale = engine::monitor_ui_scale(window->monitors(), centre);
        }
        return editor_ui_scale_for(context.user_settings().uiScale, monitorScale, editor_rasterizer_density(context));
    }

    f32 editor_ui_scale_for(u32 uiScalePercent, f32 monitorScale, f32 rasterizerDensity) noexcept {
        const u32 percent = std::clamp(uiScalePercent, MIN_UI_SCALE, MAX_UI_SCALE);
        const f32 scale = std::isfinite(monitorScale) && monitorScale > 0.0f ? monitorScale : 1.0f;
        const f32 density = std::isfinite(rasterizerDensity) && rasterizerDensity > 0.0f ? rasterizerDensity : 1.0f;
        return static_cast<f32>(percent) / 100.0f * scale / density;
    }

    u32 editor_max_texture_size(const editor_context &context) noexcept {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The device the renderer, and with it the ImGui backend's font texture, was created on.
        if (const rhi::device *device = context.engine_context().device; device != nullptr) {
            const u32 limit = device->capabilities().maxTextureDimension2d;
            if (limit > 0) {
                return limit;
            }
        }
#else
        (void) context;
#endif
        return kit::DEFAULT_MAX_TEXTURE_SIZE;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // theme_applier

    theme_applier::theme_applier() = default;

    theme_applier::~theme_applier() {
        release();
    }

    const theme &theme_applier::shown(const editor_context &context) const noexcept {
        return mPreview.has_value() ? *mPreview : context.themes().active();
    }

    void theme_applier::set_preview(theme value) {
        mPreview = std::move(value);
        ++mPreviewChanges;
    }

    void theme_applier::clear_preview() noexcept {
        if (!mPreview.has_value()) {
            return;
        }
        mPreview.reset();
        ++mPreviewChanges;
    }

    void theme_applier::attach_kit(kit::kit_context *kit) noexcept {
        mKit = kit;
        mStyleDue = true;
    }

    void theme_applier::request_refresh() noexcept {
        mStyleDue = true;
    }

    void theme_applier::reload_fonts() noexcept {
        mFontsRequested = true;
    }

    bool theme_applier::apply_style(editor_context &context) {
        if (ImGui::GetCurrentContext() == nullptr) {
            return false;
        }
        // The user setting may change at any time (Preferences > Code Font); it rebakes nothing.
        typography().set_code_ligatures(context.user_settings().codeLigatures);
        track_current_context();
        const u64 revision = context.themes().revision();
        // The UI scale moves without a theme change: the uiScale setting, or the window dragged to a display with
        // another content scale. The kit's tokens follow it, as the typography does at the next load_fonts().
        const f32 scale = editor_ui_scale(context);
        const bool unchanged =
          revision == mAppliedRevision && mPreviewChanges == mAppliedPreviewChanges && scale == mAppliedScale;
        if (!mStyleDue && unchanged) {
            return false;
        }
        const theme &value = shown(context);
        if (mKit != nullptr) {
            mKit->apply_theme(value, scale);
        } else {
            // The style a kit context would write: the canary on the stock-widget colours in Debug builds.
            apply_theme_style(value, ImGui::GetStyle(), kit::DEFAULT_STOCK_STYLE);
        }
        apply_gizmo_style(value.colours, gizmo_highlight::ACCENT);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (renderer::renderer *instance = context.renderer(); instance != nullptr) {
            // Display-referred, as the theme writes it: the renderer encodes it for its swapchain.
            instance->set_back_buffer_clear(back_buffer_colour(value));
        }
#endif
        mAppliedRevision = revision;
        mAppliedPreviewChanges = mPreviewChanges;
        mAppliedScale = scale;
        mStyleDue = false;
        ++mStyleApplications;
        return true;
    }

    bool theme_applier::fonts_due(const editor_context &context) const noexcept {
        const ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == nullptr || current->WithinFrameScope || current->IO.Fonts == nullptr) {
            return false;
        }
        if (current->IO.Fonts->Locked) {
            return false;
        }
        if (current != mContext || !mFontsLoaded || mFontsRequested) {
            return true;
        }
        const kit::typography *attached = attached_typography();
        const kit::typography *active = attached != nullptr ? attached : mOwnTypography.get();
        if (active != mLoadedTypography || shown(context).fonts != mRequestedFonts) {
            return true;
        }
        if (font_texture_limit(context) != mRequestedTextureLimit) {
            return true;
        }
        return editor_ui_scale(context) != mRequestedScale || editor_rasterizer_density(context) != mRequestedDensity;
    }

    bool theme_applier::load_fonts(editor_context &context) {
        if (!fonts_due(context)) {
            ready_glyphs(context);
            return false;
        }
        track_current_context();
        const theme &value = shown(context);
        const std::vector<std::filesystem::path> folders = font_folders(context);
        const f32 scale = editor_ui_scale(context);
        const f32 density = editor_rasterizer_density(context);
        const u32 textureLimit = font_texture_limit(context);
        kit::typography &type = typography();
        type.set_code_ligatures(context.user_settings().codeLigatures);
        if (!type.try_rebuild(value, scale, folders, density, textureLimit).has_value()) {
            // INVALID_STATE: fonts_due() said no frame is open, so this does not happen; the next call tries again.
            return false;
        }
        mRequestedFonts = value.fonts;
        mRequestedScale = scale;
        mRequestedDensity = density;
        mRequestedTextureLimit = textureLimit;
        mLoadedTypography = &type;
        mLoadedFonts = type.report().fonts;
        mFontsLoaded = true;
        mFontsRequested = false;
        ++mFontLoads;
        ready_glyphs(context);
        mUploadedGlyphs = type.texture_revision();
        invalidate_font_texture(context);
        return true;
    }

    void theme_applier::ready_glyphs(editor_context &context) {
        const ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == nullptr || current->WithinFrameScope || current != mContext || !mFontsLoaded) {
            return;
        }
        kit::typography &type = typography();
        const std::span<const module_panel_entry> panels = context.module_consumer().panels();
        const bool legacy = std::any_of(panels.begin(), panels.end(), [](const module_panel_entry &panel) {
            return panel.record == module_panel_record::LEGACY;
        });
        if (legacy) {
            type.add_stock_characters();
        }
        (void) type.make_room();
    }

    bool theme_applier::upload_glyphs(editor_context &context) {
        const u64 revision = typography().texture_revision();
        if (revision == mUploadedGlyphs) {
            return false;
        }
        mUploadedGlyphs = revision;
        invalidate_font_texture(context);
        return true;
    }

    u32 theme_applier::font_texture_limit(const editor_context &context) const noexcept {
        const u32 limit = editor_max_texture_size(context);
        return mFontTextureCap > 0 ? std::min(mFontTextureCap, limit) : limit;
    }

    std::vector<std::filesystem::path> theme_applier::font_folders(const editor_context &context) const {
        if (!mFontFolders.empty()) {
            return mFontFolders;
        }
        std::vector<std::filesystem::path> folders = {};
        if (!context.user_config_directory().empty()) {
            folders.push_back(context.user_config_directory() / kit::text::FONT_FOLDER_NAME);
        }
        folders.push_back(context.engine().engine_directory() / kit::text::FONT_FOLDER_NAME);
        return folders;
    }

    void theme_applier::set_font_folders(std::vector<std::filesystem::path> folders) {
        mFontFolders = std::move(folders);
        mFontsRequested = true;
    }

    void theme_applier::set_typography(kit::typography *typography) noexcept {
        if (typography == mTypography) {
            return;
        }
        mTypography = typography;
        mFontsRequested = true;
    }

    kit::typography &theme_applier::typography() {
        if (kit::typography *attached = attached_typography(); attached != nullptr) {
            return *attached;
        }
        if (mOwnTypography == nullptr) {
            mOwnTypography = std::make_unique<kit::typography>();
        }
        return *mOwnTypography;
    }

    void theme_applier::release() noexcept {
        if (mContext != nullptr) {
            ImGui::RemoveContextHook(mContext, mContextHook);
        }
        mContext = nullptr;
        mContextHook = 0;
        mStyleDue = true;
        mFontsLoaded = false;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    kit::typography *theme_applier::attached_typography() const noexcept {
        if (mTypography != nullptr) {
            return mTypography;
        }
        return mKit != nullptr ? &mKit->type() : nullptr;
    }

    void theme_applier::track_current_context() {
        ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == mContext) {
            return;
        }
        // Another context (a project switch, a test's frame scope): everything is applied to it afresh.
        release();
        if (current == nullptr) {
            return;
        }
        ImGuiContextHook hook = {};
        hook.Type = ImGuiContextHookType_Shutdown;
        hook.Callback = &theme_applier_bridge::context_shutdown;
        hook.UserData = this;
        mContextHook = ImGui::AddContextHook(current, &hook);
        mContext = current;
    }
}
