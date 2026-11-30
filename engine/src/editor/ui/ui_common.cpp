#include "editor/ui/ui_common.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/editor_layer.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/device.h"
#endif

#include <format>
#include <utility>

namespace conjure::editor::ui::support {

    core::result<core::json::document> run_command(
      editor_context &context,
      std::string_view name,
      core::json::document args,
      u64 coalesceKey
    ) {
        command_request request = {};
        request.name = std::string(name);
        request.args = std::move(args);
        request.clientId = 0;
        request.coalesceKey = coalesceKey;
        core::result<core::json::document> result = context.dispatcher().execute(request);
        if (!result.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "ui: {} failed: {}", name, result.get_error().message());
        }
        return result;
    }

    void fire_command(editor_context &context, std::string_view name, core::json::document args) {
        (void) run_command(context, name, std::move(args), 0);
    }

    u64 coalesce_key(std::string_view guid, std::string_view path) {
        u64 hash = core::hash::fnv1a64(guid);
        hash = core::hash::fnv1a64(path, hash);
        return hash == 0 ? 1 : hash;
    }

    std::string error_text(const core::error &error) {
        return std::format("{}: {}", error.code_name(), error.message());
    }

    bool frame_is_open() noexcept {
        return kit::frame_is_open();
    }

    const theme &shown_theme(const editor_context &context) noexcept {
        // The UI host is the attached editor_layer in the windowed editor; anything else (a test's host, none) has no
        // preview to show.
        const editor_layer *layer = dynamic_cast<const editor_layer *>(context.ui_host());
        if (layer == nullptr) {
            return context.themes().active();
        }
        return layer->themes().shown(context);
    }

    theme_applier *theme_applier_of(editor_context &context) noexcept {
        editor_layer *layer = dynamic_cast<editor_layer *>(context.ui_host());
        return layer != nullptr ? &layer->themes() : nullptr;
    }

    std::filesystem::path path_from_utf8(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    std::string utf8_from_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    std::string_view trim_path_text(std::string_view text) noexcept {
        std::string_view trimmed = core::str::trim(text);
        if (trimmed.size() >= 2 && trimmed.front() == '"' && trimmed.back() == '"') {
            trimmed = core::str::trim(trimmed.substr(1, trimmed.size() - 2));
        }
        return trimmed;
    }

    std::string gpu_adapter_name(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::renderer *renderer = context.renderer();
        if (renderer == nullptr) {
            return {};
        }
        return renderer->device().capabilities().adapterName;
#else
        (void) context;
        return {};
#endif
    }

    std::string_view gpu_backend_name(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const renderer::renderer *renderer = context.renderer();
        if (renderer == nullptr) {
            return {};
        }
        switch (renderer->device().capabilities().backend) {
            case rhi::graphics_backend::D3D12:
                return "D3D12";
            case rhi::graphics_backend::VULKAN:
                return "Vulkan";
            case rhi::graphics_backend::NULL_DEVICE:
                return "Null";
            default:
                return {};
        }
#else
        (void) context;
        return {};
#endif
    }
}
