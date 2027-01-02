#include "editor/ui/panels/picture_tab.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/ui/asset_pictures.h"
#include "editor/ui/cooked_files.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/renderer/environment_asset.h"
#include "conjure/renderer/imgui_renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr u32 SIDE = renderer::texture_asset::TILE_SIDE;

        [[nodiscard]] f64 picture_time() {
            return core::default_clock().now_seconds();
        }

        void let_go(renderer::renderer &instance, renderer::gpu_texture_id id, u64 handle) {
            if (handle != 0) {
                instance.imgui()->unregister_texture(handle);
            }
            if (id.is_valid()) {
                instance.release_texture(id);
            }
        }
    }

    picture_tiles picture_tiles::visible(const picture_view &view, bool sky) {
        const auto &image = view.image;
        const auto size = view.pixels;
        const auto low = glm::max(math::vec2(0), view.canvas.min - image.origin);
        const auto high = glm::min(math::vec2(size) * image.scale, view.canvas.max - image.origin);
        const u32 levels = renderer::mip_count_for(size.x, size.y);
        u32 mip = 0;
        math::uvec2 first = {};
        math::uvec2 end = {};
        math::uvec2 extent = {};
        math::vec2 factor = {};
        for (;;) {
            extent = {std::max(1u, size.x >> mip), std::max(1u, size.y >> mip)};
            // The last odd pixel belongs to the last block. Use the actual mip's extent on both axes.
            factor = math::vec2(size) * image.scale / math::vec2(extent);
            first = math::uvec2(low / factor) / SIDE;
            end = glm::min(math::uvec2(glm::ceil(high / factor / static_cast<f32>(SIDE))),
              (extent + (SIDE - 1u)) / SIDE);
            const u32 count = (end.x - first.x) * (end.y - first.y);
            const f32 ratio = std::ldexp(image.scale, static_cast<int>(mip));
            // One slot is reserved for a whole-picture fallback at every zoom.
            if (sky || mip + 1 == levels || (count < MAX_TILES && ratio > 0.5f)) {
                break;
            }
            ++mip;
        }
        return {mip, first, end, extent};
    }

    struct picture_tab::answer {
        std::optional<block> key = {};
        std::optional<renderer::texture_asset::picture_info> info = {};
        std::optional<renderer::texture_asset> pixels = {};
        bool deferred = false;
        std::atomic<bool> ready = false;

        void load(const cooked_place &place, assets::asset_id id, u64 hash) {
            // A full queue can execute even LOW jobs inline. Never do file IO on the UI thread.
            if (core::jobs::is_main_thread()) {
                deferred = true;
                return;
            }
            auto opened = open_cooked_file(place, id, hash);
            if (!opened.has_value()) {
                return;
            }
            const auto &source = opened.value();
            const u64 start = source.payloadOffset;
            if (source.type == assets::asset_type_traits<renderer::environment_asset>::id()) {
                // Use the same face, exposure and conversion as the Assets preview.
                auto sky = renderer::environment_asset::read_preview(*source.file, start, asset_pictures::MAX_SIDE);
                if (sky.has_value()) {
                    for (const auto &face : sky.value().mips()) {
                        if (face.width > SIDE || face.height > SIDE) {
                            continue;
                        }
                        auto copy = renderer::texture_asset::from_rgba8(
                          face.width, face.height, face.pixels, renderer::texture_colour_space::SRGB, false
                        );
                        if (copy.has_value()) {
                            info.emplace().size = {face.width, face.height};
                            pixels = std::move(copy).value();
                        }
                        break;
                    }
                }
            } else if (!key) {
                auto header = renderer::texture_asset::read_picture(*source.file, start, source.payloadSize);
                if (header.has_value()) {
                    info = std::move(header).value();
                }
            } else {
                auto tile = renderer::texture_asset::read_tile(
                  *source.file, start, source.payloadSize, key->mip, key->index
                );
                if (tile.has_value()) {
                    pixels = std::move(tile).value();
                }
            }
        }
    };

    void picture_tab::request(editor_context &context, assets::asset_id id, std::optional<block> key) {
        auto *jobs = context.engine_context().jobs;
        const auto *database = context.asset_database();
        const auto *cache = database != nullptr ? database->cache() : nullptr;
        const auto place = cache != nullptr ? cooked_place_of(*cache) : std::nullopt;
        if (!place || jobs == nullptr) {
            mReason = "No imported picture is available.";
            return;
        }
        if (jobs->worker_count() == 0) {
            mReason = "No worker is available to open this picture.";
            return;
        }
        mRead = std::make_shared<answer>();
        mRead->key = key;
        (void) jobs->schedule([reply = mRead, where = *place, id, hash = mHash] {
            reply->load(where, id, hash);
            reply->ready.store(true, std::memory_order_release);
        }, core::jobs::job_priority::LOW);
    }

    void picture_tab::receive(renderer::renderer *instance, picture_uploads &budget) {
        if (!mRead || !mRead->ready.load(std::memory_order_acquire)) {
            return;
        }
        if (mRead->pixels && !budget.admit(picture_time())) {
            return;
        }
        const auto answerRead = std::move(mRead);
        if (answerRead->deferred) {
            // This frame can now ask for the header or the tile the view still needs.
            return;
        }
        if (!answerRead->info && !answerRead->pixels) {
            mReason = "Could not read the imported picture.";
            return;
        }
        if (answerRead->info) {
            mInfo = std::move(answerRead->info);
            if (mInfo->sheet) {
                // read_picture has checked the cut against these dimensions on the worker.
                mGrid = mInfo->sheet->layout(mInfo->size.x, mInfo->size.y).value();
            }
            mSky = answerRead->pixels.has_value();
        }
        if (answerRead->pixels && instance != nullptr && mBackend != nullptr) {
            const f64 start = picture_time();
            answerRead->pixels->set_name("Picture preview tile");
            const auto texture = instance->upload_texture({}, *answerRead->pixels);
            const f64 elapsed = picture_time() - start;
            CONJURE_LOG_TRACE(LOG_EDITOR, "Picture tile frame {} queued in {:.3f} ms", budget.frame, 1000.0 * elapsed);
            if (!texture.is_valid()) {
                mReason = "Could not display the picture.";
                return;
            }
            mTiles.push_back({answerRead->key.value_or(block{}), texture});
        }
    }

    void picture_tab::clear(editor_context &context) {
        auto *instance = context.renderer();
        if (instance != nullptr && mBackend != nullptr && instance->imgui() == mBackend) {
            for (const auto &tile : mTiles) {
                let_go(*instance, tile.texture, tile.handle);
            }
            let_go(*instance, {}, mResident.handle);
        }
        mResident = {};
        mTiles.clear();
        mShown = {};
        mRead.reset();
        mInfo.reset();
        mGrid.reset();
        mDragging = false;
    }

    void picture_tab::update_tiles(editor_context &context, assets::asset_id id) {
        auto &instance = *context.renderer();
        const auto wanted = picture_tiles::visible(mView, mSky);
        const auto cover = mTiles.front().key;
        const auto prune = [&] {
            std::erase_if(mTiles, [&](const page &tile) {
                const auto key = tile.key;
                if (key == cover || wanted.contains(key.mip, key.index) || mShown.contains(key.mip, key.index)) {
                    return false;
                }
                let_go(instance, tile.texture, tile.handle);
                return true;
            });
        };

        // Never promote a page just because it was queued. Replace the old rectangle in one step so
        // a transparent texel never blends with another copy of itself.
        const auto span = wanted.limit - wanted.begin;
        const u32 count = span.x * span.y;
        std::array<bool, picture_tiles::MAX_TILES> present = {};
        u32 ready = 0;
        for (const auto &tile : mTiles) {
            if (wanted.contains(tile.key.mip, tile.key.index)) {
                const auto offset = tile.key.index - wanted.begin;
                present[offset.y * span.x + offset.x] = true;
                if (instance.is_texture_ready(tile.texture)) {
                    ++ready;
                } else if (instance.pending_upload_count() == 0) {
                    mReason = "Could not display the picture.";
                    return;
                }
            }
        }
        if (ready == count) {
            mShown = wanted;
        }
        prune();
        if (mRead || ready == count) {
            return;
        }
        const auto end = present.begin() + count;
        const auto missing = std::find(present.begin(), end, false);
        if (missing == end) {
            return;
        }
        // If the cache is full and a wanted page is missing, at least one page belongs only to
        // the old view. Trim an old row or the part that scrolled out. The cover fills any gap.
        if (mTiles.size() == picture_tiles::MAX_TILES) {
            if (mShown.level != wanted.level) {
                --mShown.limit.y;
            } else {
                mShown.begin = glm::max(mShown.begin, wanted.begin);
                mShown.limit = glm::min(mShown.limit, wanted.limit);
            }
            prune();
        }
        CONJURE_ASSERT(mTiles.size() < picture_tiles::MAX_TILES, "the next page needs a free slot");
        const u32 index = static_cast<u32>(missing - present.begin());
        const math::uvec2 offset(index % span.x, index / span.x);
        request(context, id, block{wanted.level, wanted.begin + offset});
    }

    void picture_tab::draw_pixels(editor_context &context, assets::asset_id id) {
        auto &instance = *context.renderer();
        const auto paint = kit::painter::window();
        const auto &image = mView.image;
        const auto size = mInfo->size;
        const bool point = image.scale > 1.0f;
        const auto show = [&](page &tile, kit::rect area) {
            if (tile.handle == 0 || tile.point != point) {
                if (tile.handle != 0) {
                    mBackend->unregister_texture(tile.handle);
                }
                tile.handle = mBackend->register_texture(tile.texture, false, point);
                tile.point = point;
            }
            paint.image(tile.handle, area);
        };
        const auto resident = mSky ? renderer::gpu_texture_id{} : instance.find_texture(id);
        if (resident.is_valid() && instance.is_texture_ready(resident)) {
            if (mResident.texture != resident || !mTiles.empty() || mRead) {
                let_go(instance, {}, mResident.handle);
                mResident = {.texture = resident};
                for (const auto &tile : mTiles) {
                    let_go(instance, tile.texture, tile.handle);
                }
                mTiles.clear();
                mShown = {};
                mRead.reset();
            }
            show(mResident, {image.at(0, 0), image.at(size.x, size.y)});
            return;
        }

        if (mResident.texture.is_valid()) {
            let_go(instance, {}, mResident.handle);
            mResident = {};
        }
        // Keep one whole-picture page for newly exposed strips, even when zooming out several levels at once.
        // The HDR preview already arrives as a single page alongside its header.
        if (mTiles.empty()) {
            if (!mRead) {
                u32 level = 0;
                while ((std::max(size.x, size.y) >> level) > SIDE) {
                    ++level;
                }
                request(context, id, block{level, {}});
            }
            return;
        }
        if (!instance.is_texture_ready(mTiles.front().texture)) {
            if (instance.pending_upload_count() == 0) {
                mReason = "Could not display the picture.";
            }
            return;
        }
        update_tiles(context, id);
        const kit::rect full = {image.at(0, 0), image.at(size.x, size.y)};
        if (mShown.limit.x <= mShown.begin.x || mShown.limit.y <= mShown.begin.y) {
            show(mTiles.front(), full);
            return;
        }
        const auto corner = [&](math::uvec2 index) {
            // Unit coordinates keep the last edge identical to the full picture even for odd-sized mips.
            const auto uv = math::vec2(glm::min(index * SIDE, mShown.pixels)) / math::vec2(mShown.pixels);
            return glm::round(image.origin + uv * math::vec2(size) * image.scale);
        };
        const auto low = corner(mShown.begin);
        const auto high = corner(mShown.limit);
        const auto fill = [&](kit::rect strip) {
            strip.min = glm::max(strip.min, mView.canvas.min);
            strip.max = glm::min(strip.max, mView.canvas.max);
            if (!strip.empty()) {
                const kit::clip_scope clip(paint, strip);
                show(mTiles.front(), full);
            }
        };
        fill({full.min, {full.max.x, low.y}});
        fill({{full.min.x, high.y}, full.max});
        fill({{full.min.x, low.y}, {low.x, high.y}});
        fill({{high.x, low.y}, {full.max.x, high.y}});
        for (auto &tile : mTiles) {
            if (mShown.contains(tile.key.mip, tile.key.index)) {
                show(tile, {corner(tile.key.index), corner(tile.key.index + 1u)});
            }
        }
    }

    void picture_tab::toolbar(editor_context &context, kit::rect area) {
        auto &kit = kit::require_kit();
        const auto &tokens = kit.tokens();
        const f32 scale = tokens.scale;
        const auto paint = kit::painter::window();
        paint.fill(area, kit::colour_token::HEAD);
        const kit::clip_scope cut(paint, area);
        const auto place = [&](f32 x, f32 width) {
            return kit::rect::at({area.min.x + x * scale, area.min.y + 4 * scale}, {width * scale, 24 * scale});
        };
        const auto fit = mView.fitting ? kit::tone::ACCENT : kit::tone::NONE;
        const auto real = !mView.fitting && mView.image.scale == 1.0f ? kit::tone::ACCENT : kit::tone::NONE;
        if (kit::button("picture_fit",
          {.label = "Fit", .emphasis = fit, .height = kit::control_height::SMALL, .fill = true}, place(8, 40))) {
            mView.fit();
        }
        (void) kit::tooltip("Fit the picture (F)");
        if (kit::button("picture_real",
          {.label = "100 %", .emphasis = real, .height = kit::control_height::SMALL, .fill = true}, place(54, 60))) {
            mView.zoom(1.0f, mView.canvas.centre());
        }
        (void) kit::tooltip("One screen pixel per picture pixel");
        const f32 right = area.width() / scale - 8;
        if (right < 172) {
            return;
        }
        const auto zoom = std::format("{:.0f} %", mView.image.scale * 100.0f);
        kit::label({zoom, kit::type_role::MONO, kit::colour_token::MUTED}, place(124, std::max(0.0f, right - 182)));
        const auto choice = [&](std::string_view key, std::string_view name, std::string_view svg, f32 x,
                                bool &value, bool editor_user_settings::*member) {
            if (!kit.icons().contains(key)) {
                const auto added = kit.icons().add(key, svg);
                CONJURE_ASSERT(added.has_value(), "the picture toolbar icon must be valid");
                (void) added;
            }
            if (kit::toggle(key, {.icon = key, .label = name, .on = value}, place(x, 24))) {
                value = !value;
                context.user_settings().*member = value;
                if (context.keeps_column_widths()) {
                    const auto saved = update_user_settings(context.user_config_directory(),
                      [member, value](editor_user_settings &settings) { settings.*member = value; });
                    if (!saved.has_value()) {
                        CONJURE_LOG_WARN(LOG_EDITOR, "Could not save the picture settings. {}",
                          saved.get_error().message());
                    }
                }
            }
            (void) kit::tooltip(name);
        };
        choice("picture.checker", "Show checkerboard",
          R"(<svg viewBox="0 0 16 16" stroke="currentColor" fill="none"><rect x="2" y="2" width="12" height="12"/>)"
          R"(<path fill="currentColor" d="M2 2h6v6H2zM8 8h6v6H8z"/></svg>)",
          right - 54, mChecker, &editor_user_settings::pictureChecker);
        choice("picture.frames", "Show frames",
          R"(<svg viewBox="0 0 16 16" stroke="currentColor" fill="none"><path )"
          R"(d="M2 2H14V14H2ZM6 2V14M10 2V14M2 6H14M2 10H14"/></svg>)",
          right - 24, mFrames, &editor_user_settings::pictureFrames);
    }

    void picture_tab::controls(bool hovered) {
        if (hovered) {
            if (const f32 wheel = kit::mouse_wheel(); wheel != 0) {
                const f32 next = mView.image.scale * std::pow(1.25f, wheel);
                mView.zoom(next, *kit::mouse_position());
                kit::capture_input();
            }
            if (kit::mouse_clicked(kit::mouse_button::LEFT) || kit::mouse_clicked(kit::mouse_button::MIDDLE)) {
                mDragging = true;
                mMiddle = kit::mouse_clicked(kit::mouse_button::MIDDLE);
                kit::focus_window();
            }
        }
        const auto button = mMiddle ? kit::mouse_button::MIDDLE : kit::mouse_button::LEFT;
        if (mDragging && kit::mouse_down(button) && !kit::application_focus_lost()) {
            if (!kit::mouse_clicked(button) && kit::mouse_delta() != math::vec2(0)) {
                mView.pan(kit::mouse_delta());
            }
            kit::capture_input();
        } else {
            mDragging = false;
        }
    }

    void picture_tab::overlay(bool hovered, u32 item) const {
        const auto &kit = kit::require_kit();
        const auto paint = kit::painter::window(item);
        const auto &image = mView.image;
        const f32 scale = kit.tokens().scale;
        const auto mouse = kit::mouse_position();
        const auto pixel = hovered && mouse ? mView.pixel_at(*mouse) : std::nullopt;
        const auto frame = pixel && mGrid && mFrames ? image.cell_at(*mGrid, *mouse) : std::nullopt;
        if (mGrid && mFrames) {
            for (u32 index = 0; index < mGrid->columns * mGrid->rows; ++index) {
                const auto cell = image.cell(*mGrid, index);
                if (cell.width() >= 4 && cell.height() >= 4) {
                    paint.stroke(cell, kit::colour_token::FAINT);
                }
            }
        }
        if (!pixel) {
            return;
        }
        std::string name = {};
        if (frame) {
            paint.stroke(image.cell(*mGrid, *frame), kit::colour_token::ACCENT, 0, 2 * scale);
            const auto &names = mInfo->sheet->names;
            name = *frame < names.size() ? names[*frame] : std::format("Frame {}", *frame + 1);
        }
        const auto xy = std::format("{}, {}", pixel->x, pixel->y);
        const f32 pad = 8 * scale;
        const f32 text = kit.metrics().measure(kit::type_role::MONO_SMALL, xy).x;
        const f32 title = name.empty() ? 0 : kit.metrics().measure(kit::type_role::HEADING, name).x + pad;
        const auto area = mView.canvas;
        const f32 width = std::min(area.width() - 20 * scale, title + text + 2 * pad);
        if (width <= 2 * pad) {
            return;
        }
        const auto chip = kit::rect::at({area.min.x + 10 * scale, area.max.y - 34 * scale}, {width, 24 * scale});
        paint.fill(chip, kit::colour_token::OVERLAY, 4 * scale);
        const f32 at = std::max(chip.min.x + pad, chip.max.x - pad - text);
        paint.text_in(kit::type_role::HEADING, {{chip.min.x + pad, chip.min.y}, {at - pad, chip.max.y}},
          kit::colour_token::STRONG, name);
        paint.text_in(kit::type_role::MONO_SMALL, {{at, chip.min.y}, {chip.max.x - pad, chip.max.y}},
          kit::colour_token::MUTED, xy);
    }

    kit::rect picture_tab::draw(
      editor_context &context, kit::rect body, const assets::asset_record &file, u64 attempt, picture_uploads &budget
    ) {
        const auto &tokens = kit::require_kit().tokens();
        budget.begin(kit::require_kit().frame(), picture_time());
        const f32 top = std::min(body.max.y, body.min.y + 32 * tokens.scale);
        const f32 split = body.max.x - std::min(body.width() * 0.5f, 290 * tokens.scale);
        const kit::rect sidebar = {{split, top}, body.max};
        const kit::rect canvas = {{body.min.x, top}, {split, body.max.y}};
        if (canvas.empty()) {
            return sidebar;
        }
        const kit::layout_guard guard;
        if (!mInitialised) {
            mInitialised = true;
            mChecker = context.user_settings().pictureChecker;
            mFrames = context.user_settings().pictureFrames;
        }
        auto *instance = context.renderer();
        auto *backend = instance != nullptr ? instance->imgui() : nullptr;
        if (mHash != file.payloadHash || mAttempt != attempt || mBackend != backend) {
            clear(context);
            mHash = file.payloadHash;
            mAttempt = attempt;
            mBackend = backend;
            mReason = {};
        }
        if (file.status == assets::asset_record_status::IMPORT_FAILED) {
            mReason = "Import failed. See Properties.";
        } else if (file.payloadHash == 0) {
            mReason = "This picture has not been imported.";
        } else if (mReason.empty()) {
            receive(instance, budget);
            if (!mRead && !mInfo && mReason.empty()) {
                request(context, file.id, std::nullopt);
            }
        }
        if (mInfo) {
            mView.resize(canvas, mInfo->size, 12 * tokens.scale);
        }
        const auto mouse = kit::mouse_position();
        const bool hover = mouse && canvas.contains(*mouse) && kit::window_hovered();
        // The active canvas blocks window hover. Remember the pan before controls() handles the release.
        const bool panning = mDragging;
        if (mInfo && mReason.empty()) {
            controls(hover);
        }
        toolbar(context, {body.min, {body.max.x, top}});
        kit::widget_scope scope("picture_canvas", canvas,
          {.focusable = false, .buttons = kit::mouse_button_flags::ALL});
        const auto &paint = scope.paint();
        const kit::clip_scope clip(paint, canvas);
        paint.fill(canvas, kit::colour_token::SUNKEN);
        if (!mInfo || !mReason.empty()) {
            paint.text_in(kit::type_role::BODY, canvas, kit::colour_token::MUTED,
              mReason.empty() ? "Opening picture…" : mReason, kit::text_align::CENTRE);
            return sidebar;
        }
        if (mChecker) {
            // Bound the squares by the viewport, even at 32x on a large texture.
            const auto &view = mView.image;
            const kit::rect image = {view.at(0, 0), view.at(mInfo->size.x, mInfo->size.y)};
            const kit::clip_scope checks(paint, image);
            const f32 side = std::round(10 * tokens.scale);
            paint.fill(canvas, kit::colour_token::CONTROL);
            const auto low = glm::max(canvas.min, image.min);
            const auto high = glm::min(canvas.max, image.max);
            bool odd = false;
            for (f32 y = low.y; y < high.y; y += side) {
                for (f32 x = low.x + (odd ? side : 0); x < high.x; x += 2 * side) {
                    paint.fill(kit::rect::at({x, y}, math::vec2(side)), kit::colour_token::CONTROL_LINE);
                }
                odd = !odd;
            }
        }
        if (backend != nullptr) {
            draw_pixels(context, file.id);
        }
        overlay(hover || (panning && scope.hovered()), scope.record_index());
        return sidebar;
    }
}

#endif
