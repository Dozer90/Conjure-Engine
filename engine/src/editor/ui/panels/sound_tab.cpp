#include "editor/ui/panels/sound_tab.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO

#include "editor/ui/cooked_files.h"
#include "editor/ui/panels/asset_tile.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"

#include "conjure/audio/clip_asset.h"
#include "conjure/core/assert.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/engine/engine_context.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    struct sound_tab::answer {
        audio::audio_clip clip = {};
        sound_waveform peaks = {};
        std::atomic<bool> cancelled = false;
        std::atomic<bool> ready = false;
        bool deferred = false;
        bool loaded = false;

        bool read(const cooked_place &place, assets::asset_id id, u64 hash) {
            auto opened = open_cooked_file(place, id, hash);
            if (!opened || opened->type != assets::asset_type_traits<audio::audio_clip>::id()) {
                return false;
            }
            auto &file = *opened->file;
            const u64 start = opened->payloadOffset;
            const u64 size = opened->payloadSize;
            if (start > file.size() || size > file.size() - start ||
              !audio::read_clip_blob_header(file, start, size)) {
                return false;
            }
            std::vector<byte> bytes(static_cast<usize>(size));
            usize done = 0;
            while (done < bytes.size()) {
                if (cancelled.load(std::memory_order_relaxed)) {
                    return false;
                }
                const usize block = std::min<usize>(256 * 1024, bytes.size() - done);
                const auto readBytes = file.read_at(start + done, std::span(bytes).subspan(done, block));
                if (!readBytes || *readBytes == 0) {
                    return false;
                }
                done += *readBytes;
            }
            auto imported = audio::load_clip_blob(bytes);
            if (!imported) {
                return false;
            }
            clip = std::move(*imported);
            return true;
        }

        void load(const cooked_place &place, assets::asset_id id, u64 hash) {
            // A full job queue can run the job inline. Retry next frame rather than
            // opening a file on the editor thread. Drop the blob before decoding peaks.
            if (core::jobs::is_main_thread()) {
                deferred = true;
            } else if (!cancelled.load() && read(place, id, hash)) {
                loaded = peaks.scan(clip, cancelled);
            }
            ready.store(true, std::memory_order_release);
        }
    };

    sound_tab::~sound_tab() {
        clear();
    }

    void sound_tab::clear() {
        mPlayer.stop();
        if (mRead) {
            mRead->cancelled.store(true, std::memory_order_relaxed);
            mRead.reset();
        }
        mHash = 0;
        mRevision = 0;
        mAttempt = 0;
        mReady = false;
        mPlayFailed = false;
        mReason = {};
    }

    void sound_tab::request(editor_context &context, assets::asset_id id) {
        auto *jobs = context.engine_context().jobs;
        const auto *database = context.asset_database();
        const auto *cache = database != nullptr ? database->cache() : nullptr;
        const auto place = cache != nullptr ? cooked_place_of(*cache) : std::nullopt;
        if (!place) {
            mReason = "No imported sound is available.";
            return;
        }
        if (!jobs || jobs->worker_count() == 0) {
            mReason = "No worker is available to open this sound.";
            return;
        }
        mRead = std::make_shared<answer>();
        (void) jobs->schedule([reply = mRead, where = *place, id, hash = mHash] {
            reply->load(where, id, hash);
        }, core::jobs::job_priority::LOW);
    }

    void sound_tab::update(editor_context &context, assets::asset_id id) {
        const auto *database = context.asset_database();
        if (id.is_null() || !database) {
            clear();
            return;
        }
        if (!mRead) {
            return;
        }
        // Even an import with identical bytes advances the revision. Leave covered
        // tabs alone in between, without copying a record and its messages each frame.
        const u64 revision = database->revision();
        if (revision != mRevision) {
            mRevision = revision;
            const auto file = database->find(id);
            if (!file || file->payloadHash != mHash || database->last_import(id).attempt != mAttempt) {
                clear();
                return;
            }
        }
        if (mReady) {
            mPlayer.update(mRead->clip.info);
        }
    }

    kit::rect sound_tab::draw(
      editor_context &context, kit::rect body, const assets::asset_record &file, u64 attempt
    ) {
        const f32 scale = kit::require_kit().tokens().scale;
        const f32 top = std::min(body.max.y, body.min.y + 32 * scale);
        const f32 split = body.max.x - std::min(body.width() * 0.5f, 290 * scale);
        const kit::rect sidebar = {{split, top}, body.max};
        const kit::rect canvas = {{body.min.x, top}, {split, body.max.y}};
        if (canvas.empty()) {
            return sidebar;
        }
        const kit::layout_guard guard;
        if (file.payloadHash != mHash || attempt != mAttempt) {
            clear();
            mHash = file.payloadHash;
            mAttempt = attempt;
        }
        if (file.status == assets::asset_record_status::IMPORT_FAILED) {
            mReason = "Import failed. See Properties.";
        } else if (file.payloadHash == 0) {
            mReason = "This sound has not been imported.";
        } else if (mReason.empty() && !mReady) {
            if (mRead && mRead->ready.load(std::memory_order_acquire)) {
                if (mRead->deferred) {
                    mRead.reset();
                } else if (!mRead->loaded) {
                    mRead.reset();
                    mReason = "Could not read the imported sound. Reimport the file and try again.";
                } else {
                    mReady = true;
                }
            }
            if (!mRead && mReason.empty()) {
                request(context, file.id);
            }
        }
        toolbar(context, {body.min, {body.max.x, top}});
        if (mReady) {
            waveform(canvas);
        } else {
            const auto text = mReason.empty() ? std::string_view("Reading sound...") : mReason;
            (void) kit::empty_state("sound_wait", {.text = text}, canvas);
        }
        return sidebar;
    }

    namespace {
        using sound_ink = kit::colour_token;

        [[nodiscard]] std::string sound_time(f64 seconds, bool shortClip) {
            const auto units = shortClip ? 100u : 10u;
            const auto ticks = static_cast<u64>(std::round(seconds * units));
            return std::format("{}:{:02}.{:0{}}", ticks / units / 60, ticks / units % 60,
              ticks % units, shortClip ? 2 : 1);
        }

        // Keep the grab when dragging off either end. Do not keep restarting the
        // decoder at the same sample when the pointer rests on a held rail.
        [[nodiscard]] std::optional<f32> dragged_fraction(const kit::widget_scope &item) {
            if (!item.held()) {
                return std::nullopt;
            }
            kit::capture_input();
            const auto mouse = kit::mouse_position();
            if (!mouse || (!kit::mouse_clicked(kit::mouse_button::LEFT) && kit::mouse_delta().x == 0.0f)) {
                return std::nullopt;
            }
            return std::clamp((mouse->x - item.bounds().min.x) / item.bounds().width(), 0.0f, 1.0f);
        }

        [[nodiscard]] std::optional<f32> sound_rail(std::string_view key, kit::rect area, f32 fraction, f32 scale) {
            const kit::widget_scope item(key, area, {.focusable = false});
            const auto changed = dragged_fraction(item);
            const auto paint = kit::painter::window();
            const f32 y = area.centre().y;
            const f32 x = area.min.x + area.width() * changed.value_or(fraction);
            paint.fill({{area.min.x, y - 2 * scale}, {area.max.x, y + 2 * scale}}, sound_ink::CONTROL_LINE, 2 * scale);
            if (x > area.min.x) {
                paint.fill({{area.min.x, y - 2 * scale}, {x, y + 2 * scale}}, sound_ink::ACCENT, 2 * scale);
            }
            paint.dot({x, y}, 10 * scale, sound_ink::STRONG);
            return changed;
        }
    }

    void sound_tab::toolbar(editor_context &context, kit::rect area) {
        auto &kit = kit::require_kit();
        const f32 scale = kit.tokens().scale;
        const auto paint = kit::painter::window();
        const kit::clip_scope cut(paint, area);
        paint.fill(area, sound_ink::HEAD);
        const auto place = [&](f32 x, f32 width) {
            return kit::rect::at({area.min.x + x * scale, area.min.y + 4 * scale}, {width * scale, 24 * scale});
        };
        if (!kit.icons().contains("sound.loop")) {
            const auto added = kit.icons().add("sound.loop",
              R"(<svg viewBox="0 0 16 16" stroke="currentColor" stroke-width="1.5" fill="none">)"
              R"(<path d="M2 7V6a2 2 0 0 1 2-2h9M10 1l3 3-3 3M14 9v1a2 2 0 0 1-2 2H3m3-3-3 3 3 3"/></svg>)");
            CONJURE_ASSERT(added.has_value(), "the sound loop icon must be valid");
            (void) added;
        }
        const bool available = context.play().can_listen();
        const bool output = context.engine_context().audio != nullptr;
        const bool playing = mPlayer.playing();
        const kit::disabled_scope disabled(!mReady || !available || !output);
        if (kit::toggle("sound_play", {.icon = playing ? "play.pause" : "play.play",
          .label = playing ? "Pause" : "Play", .on = playing}, place(8, 24))) {
            if (playing) {
                mPlayer.pause();
            } else {
                mPlayFailed = !mPlayer.play(context, mRead->clip);
            }
        }
        (void) kit::tooltip(!context.play().is_editing() ? "Stop the game to listen." :
          !available ? "Waiting for the game to finish playing sound." :
          !output ? "Audio is off." : playing ? "Pause" : "Play");
        if (kit::toggle("sound_loop", {.icon = "sound.loop", .label = "Loop", .on = mPlayer.looping()},
          place(38, 24))) {
            mPlayer.loop(!mPlayer.looping());
        }
        (void) kit::tooltip("Loop");
        const f32 right = area.width() / scale - 16;
        const f64 length = mReady ? mRead->clip.duration_seconds() : 0.0;
        const bool brief = length < 1.0;
        f32 afterTime = 76.0f;
        if (mReady && right >= 340) {
            const auto now = sound_time(mPlayer.position(), brief);
            const auto total = std::format(" / {}", sound_time(length, brief));
            const auto width = [&](std::string_view text) {
                return std::ceil(kit.metrics().measure(kit::type_role::MONO, text).x / scale);
            };
            const f32 divider = 73 + width(now);
            paint.text_in(kit::type_role::MONO, place(73, divider - 73), sound_ink::STRONG, now);
            paint.text_in(kit::type_role::MONO, place(divider, width(total)), sound_ink::MUTED, total);
            afterTime = divider + width(total) + 18;
        }
        const f32 volumeWidth = right >= 500 ? 104.0f : 64.0f;
        const f32 speaker = right - volumeWidth - 28;
        const f32 beforeVolume = right >= 200 ? speaker - 36 : right;
        if (beforeVolume > afterTime + 24) {
            const f32 fraction = length > 0.0 ? static_cast<f32>(mPlayer.position() / length) : 0.0f;
            if (const auto to = sound_rail("sound_seek", place(afterTime, beforeVolume - afterTime), fraction, scale)) {
                mPlayer.seek(static_cast<f64>(*to) * length, length);
            }
            (void) kit::tooltip("Jump to a position");
        }
        if (right >= 200) {
            const auto rule = place(speaker - 16, 1).min;
            paint.line({rule.x, rule.y + 4 * scale}, {rule.x, rule.y + 20 * scale}, sound_ink::LINE);
            const auto icon = place(speaker, 16).min + math::vec2(0.0f, 4 * scale);
            paint.icon(SOUND_TILE_ICON, icon, 16 * scale, sound_ink::MUTED);
            const auto volume = place(right - volumeWidth, volumeWidth);
            if (const auto gain = sound_rail("sound_volume", volume, mPlayer.volume(), scale)) {
                mPlayer.volume(*gain);
            }
            (void) kit::tooltip("Listening volume. This does not change the file.");
        }
    }

    namespace {
        void sound_ruler(const kit::painter &paint, kit::rect plot, f64 length, f32 scale) {
            // Leave room for a label at each major tick, from milliseconds to minutes.
            const f64 minimum = length * 64.0 * static_cast<f64>(scale) / static_cast<f64>(plot.width());
            constexpr std::array STEPS = {
              0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0,
              300.0, 600.0, 900.0, 1800.0, 3600.0,
            };
            const auto step = std::lower_bound(STEPS.begin(), STEPS.end(), minimum);
            const f64 interval = step != STEPS.end() ? *step : std::ceil(minimum / 3600.0) * 3600.0;
            const u32 divisions = interval == 15.0 ? 3u : 5u;
            for (u32 tick = 0;; ++tick) {
                const f64 time = interval * tick / divisions;
                if (time > length) {
                    break;
                }
                const bool major = tick % divisions == 0;
                const f32 x = plot.min.x + plot.width() * static_cast<f32>(time / length);
                const f32 y = plot.min.y;
                paint.line({x, y}, {x, plot.max.y}, major ? sound_ink::LINE : sound_ink::PANEL);
                paint.line({x, y - (major ? 7.0f : 4.0f) * scale}, {x, y}, sound_ink::CONTROL_LINE);
                if (!major) {
                    continue;
                }
                const auto seconds = static_cast<u64>(time);
                const auto text = interval < 1.0 ? std::format("{} ms", std::lround(time * 1000.0))
                  : std::format("{}:{:02}", seconds / 60, seconds % 60);
                // The last one ends inside the picture too.
                const f32 left = std::max(plot.min.x, std::min(x, plot.max.x - 11 * scale) - 29 * scale);
                const auto label = kit::rect::at({left, y - 28 * scale}, {58 * scale, 20 * scale});
                paint.text_in(kit::type_role::MONO_SMALL, label, sound_ink::MUTED, text,
                  tick == 0 ? kit::text_align::LEFT : kit::text_align::CENTRE);
            }
        }

        void sound_channel(
          const kit::painter &paint, kit::rect lane, const std::vector<sound_peak> &peaks, f32 cursor
        ) {
            const f32 y = lane.centre().y;
            const f32 half = lane.height() * 0.47f;
            for (const f32 offset : {-0.25f, 0.25f}) {
                paint.line({lane.min.x, y + lane.height() * offset}, {lane.max.x, y + lane.height() * offset},
                  sound_ink::PANEL);
            }
            paint.line({lane.min.x, y}, {lane.max.x, y}, sound_ink::CONTROL_LINE);
            // Collapse the whole interval under each pixel, including its quietest
            // trough and highest crest. Short clips can stretch across several pixels.
            const auto width = static_cast<usize>(std::ceil(lane.width()));
            for (usize i = 0; i < width; ++i) {
                const usize begin = i * peaks.size() / width;
                const usize end = std::max(begin + 1, (i + 1) * peaks.size() / width);
                auto peak = peaks[begin];
                for (usize n = begin + 1; n < end; ++n) {
                    peak.low = std::min(peak.low, peaks[n].low);
                    peak.high = std::max(peak.high, peaks[n].high);
                }
                const f32 x = lane.min.x + static_cast<f32>(i);
                const f32 top = y - half * std::min(1.0f, peak.high);
                const f32 bottom = y - half * std::max(-1.0f, peak.low);
                const auto colour = x < cursor ? sound_ink::ACCENT : sound_ink::MUTED;
                paint.fill({{x, top}, {x + 1, std::max(top + 1, bottom)}}, colour);
            }
        }
    }

    void sound_tab::waveform(kit::rect area) {
        const f32 scale = kit::require_kit().tokens().scale;
        const auto paint = kit::painter::window();
        const kit::clip_scope cut(paint, area);
        const auto &channels = mRead->peaks.channels;
        const bool stereo = !channels[1].empty();
        const f64 length = mRead->clip.duration_seconds();
        const f32 top = area.min.y + 30 * scale;
        const kit::rect plot = {{area.min.x + (stereo ? 32.0f : 14.0f) * scale, top},
          {area.max.x - 18 * scale, area.max.y}};
        paint.fill(area, sound_ink::SUNKEN);
        if (plot.empty() || length <= 0.0) {
            return;
        }
        const kit::rect seek = {{plot.min.x, area.min.y}, plot.max};
        const kit::widget_scope wave("sound_wave", seek, {.focusable = false});
        if (const auto fraction = dragged_fraction(wave)) {
            mPlayer.seek(static_cast<f64>(*fraction) * length, length);
        }
        const f32 cursor = plot.min.x + plot.width() * static_cast<f32>(mPlayer.position() / length);
        paint.fill({area.min, {area.max.x, top}}, sound_ink::HEAD);
        if (cursor > plot.min.x) {
            paint.fill({plot.min, {cursor, plot.max.y}}, sound_ink::ROW_HOVERED);
        }
        sound_ruler(paint, plot, length, scale);
        if (stereo) {
            const f32 mid = plot.centre().y;
            paint.line({area.min.x, mid}, {area.max.x, mid}, sound_ink::CONTROL_LINE);
            const kit::rect left = {plot.min, {plot.max.x, mid}};
            const kit::rect right = {{plot.min.x, mid}, plot.max};
            paint.text_in(kit::type_role::MONO_SMALL, {{area.min.x, top}, {plot.min.x, mid}},
              sound_ink::BODY_TEXT, "L", kit::text_align::CENTRE);
            paint.text_in(kit::type_role::MONO_SMALL, {{area.min.x, mid}, {plot.min.x, plot.max.y}},
              sound_ink::BODY_TEXT, "R", kit::text_align::CENTRE);
            sound_channel(paint, left, channels[0], cursor);
            sound_channel(paint, right, channels[1], cursor);
        } else {
            sound_channel(paint, plot, channels[0], cursor);
        }
        paint.line({cursor, top}, {cursor, area.max.y}, sound_ink::STRONG, 1.0f);
        const f32 r = 5 * scale;
        const std::array<math::vec2, 5> handle = {{
          {cursor - r, top - 7 * scale}, {cursor + r, top - 7 * scale},
          {cursor + r, top}, {cursor, top + r}, {cursor - r, top},
        }};
        paint.polygon(handle, sound_ink::STRONG, sound_ink::STRONG);
        if (mPlayFailed) {
            const auto message = kit::rect::at(plot.min, {plot.width(), 24 * scale});
            paint.fill(message, sound_ink::HEAD);
            paint.text_in(kit::type_role::BODY, message, sound_ink::WARNING,
              "Could not start listening. Try Play again.", kit::text_align::CENTRE);
        }
    }
}

#endif
