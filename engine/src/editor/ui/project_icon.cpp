#include "editor/ui/project_icon.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/ui/editor_icon.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/error.h"
    #include "conjure/core/image.h"
    #include "conjure/core/jobs/job_system.h"
    #include "conjure/core/jobs/main_thread.h"
    #include "conjure/core/native_path.h"
    #include "conjure/core/result.h"
    #include "conjure/core/vfs/file_system.h"
    #include "conjure/core/vfs/memory_file_system.h"
    #include "conjure/core/vfs/mount_table.h"
    #include "conjure/engine/project.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/texture_asset.h"
#endif

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    namespace {
        // The high half of the pictures' ids, which no asset has: "recicons" as a number.
        constexpr u64 RECENT_ICON_HIGH = 0x72656369636f6e73ull;

        [[nodiscard]] assets::asset_id recent_icon_id(u64 number) noexcept {
            return assets::asset_id(RECENT_ICON_HIGH, number);
        }

        /// <summary>
        /// Whether 'path' names something below 'folder', by their spelling.
        /// </summary>
        [[nodiscard]] bool icon_lies_in(const std::filesystem::path &path, const std::filesystem::path &folder) {
            const std::filesystem::path relative = path.lexically_relative(folder);
            return !relative.empty() && *relative.begin() != std::filesystem::path("..");
        }

        /// <summary>
        /// The file of the picture a project names as its icon. NOT_FOUND for a project with Conjure's icon and for a
        /// picture outside the project's own folder, links followed: the list shows projects that nobody answered for,
        /// and what such a file names is not looked for elsewhere on the machine or the network.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> find_icon(const engine::project &project) {
            const std::string &named = project.description().icon;
            if (named.empty()) {
                return core::make_error(core::error_code::NOT_FOUND, "no icon of its own");
            }
            CONJURE_TRY_ASSIGN(const auto parts, core::vfs::mount_table::split(named));
            const std::filesystem::path &root = project.root_directory();
            const std::filesystem::path file = project.assets_directory() / support::path_from_utf8(parts.second);
            if (parts.first != "assets" || !icon_lies_in(file, root.lexically_normal())) {
                return core::make_error(core::error_code::NOT_FOUND, "'{}' is not in the project", named);
            }
            std::error_code error = {};
            const std::filesystem::path realRoot = core::canonical_path(root, error);
            const std::filesystem::path real = error ? std::filesystem::path() : core::canonical_path(file, error);
            if (error || !icon_lies_in(real, realRoot)) {
                return core::make_error(core::error_code::NOT_FOUND, "'{}' is not in the project", named);
            }
            return real;
        }

        /// <summary>
        /// A project's icon for 'side' pixels, cut from the picture's own file as read_preview cuts it from the cooked
        /// one for the Assets panel and Project Settings. A job's work: a large picture takes a while.
        /// </summary>
        [[nodiscard]] core::result<renderer::texture_asset> read_recent_icon(
          const std::filesystem::path &projectFile,
          u32 side
        ) {
            constexpr renderer::texture_colour_space SRGB = renderer::texture_colour_space::SRGB;
            CONJURE_TRY_ASSIGN(
              const engine::project project,
              engine::project::load(projectFile, engine::project_parse_warnings::QUIET)
            );
            CONJURE_TRY_ASSIGN(const std::filesystem::path file, find_icon(project));
            CONJURE_TRY_ASSIGN(
              const renderer::texture_asset whole,
              renderer::texture_asset::load_from_file(file, SRGB)
            );
            // Only the level the preview is cut from goes through the cooked form.
            const std::span<const renderer::texture_mip> levels = whole.mips();
            usize index = 0;
            while (index + 1 < levels.size() && std::min(levels[index + 1].width, levels[index + 1].height) >= side) {
                ++index;
            }
            const renderer::texture_mip &level = levels[index];
            CONJURE_TRY_ASSIGN(
              const renderer::texture_asset reduced,
              renderer::texture_asset::from_rgba8(level.width, level.height, level.pixels, SRGB, false)
            );
            core::vfs::memory_file_system scratch = {};
            CONJURE_TRY(scratch.write_file("icon", reduced.write_blob()));
            CONJURE_TRY_ASSIGN(const std::unique_ptr<core::vfs::file> blob, scratch.open_read("icon"));
            CONJURE_TRY_ASSIGN(renderer::texture_asset picture, renderer::texture_asset::read_preview(*blob, 0, side));
            if (is_transparent(picture)) {
                return core::make_error(core::error_code::UNSUPPORTED, "a transparent picture");
            }
            return picture;
        }
    }

    struct recent_icons::reads {
        struct finished {
            std::string projectFile = "";
            std::optional<renderer::texture_asset> texture = std::nullopt;
            bool skipped = false;                       // no worker took it
        };

        std::mutex mutex = {};
        std::optional<finished> done = std::nullopt;    // guarded by mutex
    };
#else
    struct recent_icons::reads {};
#endif

    project_icon_look project_icon::show(editor_context &context, std::string_view path, u32 side) {
        project_icon_look look = {};
        // Without a chosen picture the last one read is let go by the frame's limits, as a tile's is.
        mPictures.begin(context, side);
        if (path.empty()) {
            look.texture = show_own(context);
        } else if (const assets::asset_database *database = context.asset_database(); database != nullptr) {
            const std::optional<assets::asset_id> id = database->find_by_path(path);
            const std::optional<assets::asset_record> record = id.has_value() ? database->find(*id) : std::nullopt;
            look.missing = !record.has_value() || record->status == assets::asset_record_status::MISSING_SOURCE;
            if (!look.missing) {
                look.texture = mPictures.show(context, *id, record->payloadHash);
            }
        }
        mPictures.end(context);
        return look;
    }

    u64 project_icon::show_own(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // An id no asset has: "Conjure's icon" as two numbers.
        constexpr assets::asset_id OWN_ID(0x636f6e6a75726569ull, 0x636f6e2d6f776e31ull);
        renderer::renderer *instance = context.renderer();
        renderer::imgui_renderer *backend = instance != nullptr ? instance->imgui() : nullptr;
        if (backend == nullptr) {
            return 0;
        }
        if (backend != mBackend || (mOwnTexture != 0 && instance->find_texture(OWN_ID) != mOwn)) {
            // Another renderer (an engine restart): what the last one held went with it.
            mBackend = backend;
            mOwn = {};
            mOwnTexture = 0;
            mOwnFailed = false;
        }
        if (mOwnTexture == 0 && !mOwnFailed) {
            mOwnFailed = true;
            const core::result<std::vector<core::image>> images = editor_icon_images();
            if (!images.has_value() || images.value().empty()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Conjure's own icon can't be shown.");
                return 0;
            }
            // The largest, with mips for the small sizes.
            const core::result<renderer::texture_asset> picture =
              renderer::texture_asset::from_image(images.value().back(), renderer::texture_colour_space::SRGB);
            if (!picture.has_value()) {
                CONJURE_LOG_WARN(LOG_EDITOR, "Conjure's own icon can't be shown. {}", picture.get_error().message());
                return 0;
            }
            mOwn = instance->upload_texture(OWN_ID, picture.value());
            if (mOwn.is_valid()) {
                mOwnTexture = backend->register_texture(mOwn);
                mOwnFailed = false;
            }
        }
        return mOwnTexture != 0 && instance->is_texture_ready(mOwn) ? mOwnTexture : 0;
#else
        (void) context;
        return 0;
#endif
    }

    recent_icons::recent_icons() :
        mReads(std::make_shared<reads>()) {}

    // The textures stay with the renderer, which may be gone by now: the start screen goes with its layer.
    recent_icons::~recent_icons() = default;

    void recent_icons::begin(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        renderer::renderer *instance = context.renderer();
        const void *backend = instance != nullptr ? instance->imgui() : nullptr;
        if (backend != mBackend) {
            // Another renderer (an engine restart): what the last one held went with it.
            mPictures.clear();
            mReads = std::make_shared<reads>();
            mReading = false;
            mBackend = backend;
        }
        if (mBackend != nullptr) {
            take_finished(context);
        }
#else
        (void) context;
#endif
    }

    u64 recent_icons::show(editor_context &context, std::string_view projectFile, u32 side) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        core::jobs::job_system *jobs = context.engine_context().jobs;
        if (mBackend == nullptr || jobs == nullptr || projectFile.empty()) {
            return 0;
        }
        const u32 wantedSide = std::clamp(side, 1u, asset_pictures::MAX_SIDE);
        if (wantedSide != mSide) {
            ask_again();
            mSide = wantedSide;
        }
        auto found = mPictures.find(projectFile);
        if (found == mPictures.end()) {
            // No picture leaves the map but all together, so the count is a number no other one has.
            shown_picture added = {};
            added.number = mPictures.size() + 1;
            found = mPictures.emplace(std::string(projectFile), added).first;
        }
        shown_picture &entry = found->second;
        const renderer::renderer *instance = context.renderer();
        if (entry.imguiTexture != 0 && instance->find_texture(recent_icon_id(entry.number)) != entry.texture) {
            // A new renderer at the old one's address: it never had this picture.
            entry.texture = {};
            entry.imguiTexture = 0;
            entry.wanted = true;
        }
        if (entry.wanted && !mReading) {
            entry.wanted = false;
            mReading = true;
            // LOW, as the recent projects' files are looked up: a main-thread wait never runs it inside a frame.
            (void) jobs->schedule([shared = mReads, file = found->first, pixels = mSide]() {
                reads::finished done = {.projectFile = file};
                if (core::jobs::is_main_thread()) {
                    // The queue was full, so it ran inline. Not in a frame.
                    done.skipped = true;
                } else if (auto read = read_recent_icon(support::path_from_utf8(file), pixels); read.has_value()) {
                    done.texture = std::move(read).value();
                }
                const std::scoped_lock lock(shared->mutex);
                shared->done = std::move(done);
            }, core::jobs::job_priority::LOW);
        }
        return entry.imguiTexture != 0 && instance->is_texture_ready(entry.texture) ? entry.imguiTexture : 0;
#else
        (void) context;
        (void) projectFile;
        (void) side;
        return 0;
#endif
    }

    void recent_icons::ask_again() noexcept {
        for (auto &[file, entry] : mPictures) {
            entry.wanted = true;
        }
    }

    void recent_icons::take_finished(editor_context &context) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        std::optional<reads::finished> done = std::nullopt;
        {
            const std::scoped_lock lock(mReads->mutex);
            done.swap(mReads->done);
        }
        if (!done.has_value()) {
            return;
        }
        mReading = false;
        const auto found = mPictures.find(done->projectFile);
        if (found == mPictures.end()) {
            return;
        }
        shown_picture &entry = found->second;
        if (done->skipped) {
            entry.wanted = true;
            return;
        }
        if (!done->texture.has_value()) {
            // Not a picture it had before either: the project may have gone back to Conjure's icon.
            let_go(context, entry);
            return;
        }
        // Under the id it has already when it was read before: the renderer replaces the picture.
        renderer::renderer *instance = context.renderer();
        entry.texture = instance->upload_texture(recent_icon_id(entry.number), *done->texture);
        if (entry.texture.is_valid() && entry.imguiTexture == 0) {
            entry.imguiTexture = instance->imgui()->register_texture(entry.texture);
        }
#else
        (void) context;
#endif
    }

    void recent_icons::let_go(editor_context &context, shown_picture &entry) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (entry.imguiTexture == 0) {
            return;
        }
        context.renderer()->imgui()->unregister_texture(entry.imguiTexture);
        context.renderer()->release_texture(entry.texture);
        entry.texture = {};
        entry.imguiTexture = 0;
#else
        (void) context;
        (void) entry;
#endif
    }

    void draw_project_icon(const kit::painter &paint, const kit::rect &area, u64 picture, bool dimmed) {
        const f32 side = std::min(area.width(), area.height());
        if (!(side > 0.0f)) {
            return;
        }
        const f32 radius = paint.tokens().px(kit::metric::RADIUS_FIELD);
        const kit::colour_token edge = dimmed ? kit::colour_token::DISABLED_LINE : kit::colour_token::FAINT;
        paint.fill(area, kit::colour_token::CONTROL, radius);
        if (picture != 0) {
            paint.image(picture, area, math::vec2(0.0f), math::vec2(1.0f), radius);
            if (dimmed) {
                // As a disabled asset field dims its picture.
                theme_colour veil = paint.tokens().colour(kit::colour_token::PANEL);
                veil.a = static_cast<u8>(255.0f * kit::DISABLED_SWATCH_MIX);
                paint.fill_colour(area, veil, radius);
            }
            paint.stroke(area, edge, radius);
            return;
        }
        paint.stroke(area, edge, radius);
        const f32 mark = std::round(side * PROJECT_ICON_SHARE);
        const math::vec2 corner(
          kit::centre_in(area.min.x, area.width(), mark),
          kit::centre_in(area.min.y, area.height(), mark)
        );
        const kit::colour_token ink = dimmed ? kit::colour_token::DISABLED_TEXT : kit::colour_token::ACCENT;
        paint.icon(CONJURE_ICON, corner, mark, ink);
    }
}
