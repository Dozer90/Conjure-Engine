#include "conjure/engine/debug_overlay_layer.h"

#if !CONJURE_DISTRIBUTION

#include "conjure/engine/diagnostics/check_registry.h"
#include "conjure/engine/engine_phase.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/frame_memory.h"
#include "conjure/engine/frame_stats.h"
#include "conjure/engine/log_category.h"

#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    #include <imgui.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <iterator>
#include <string_view>
#include <system_error>

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// A number printed with a fixed count of decimals: the text of std::format's "{:.Nf}". MSVC's std::format
    /// allocates a buffer for every floating-point argument with a precision, so the overlay formats its
    /// milliseconds through this instead (std::to_chars into a stack buffer) and a frame allocates nothing.
    /// </summary>
    struct fixed_decimals {
        f64 value = 0.0;
        i32 decimals = 2;

        constexpr fixed_decimals(f64 number, i32 places) noexcept : value(number), decimals(places) {}

        // Widened explicitly: an f32 argument would otherwise be an implicit float-to-double promotion, which
        // Clang's -Wdouble-promotion rejects.
        constexpr fixed_decimals(f32 number, i32 places) noexcept : value(static_cast<f64>(number)), decimals(places) {}
    };

    // Room for any f64 in fixed notation with the overlay's decimals: a sign, 309 integer digits, the point and
    // the decimals. A text that does not fit (more decimals than this leaves room for) falls back to std::format.
    constexpr usize FIXED_DECIMALS_CAPACITY = 352;
}

template <>
struct std::formatter<fixed_decimals> : std::formatter<std::string_view> {
    template <typename FormatContext>
    auto format(const fixed_decimals &number, FormatContext &context) const {
        std::array<char, FIXED_DECIMALS_CAPACITY> buffer = {};
        const std::to_chars_result written = std::to_chars(
          buffer.data(), buffer.data() + buffer.size(), number.value, std::chars_format::fixed, number.decimals
        );
        if (written.ec != std::errc{}) {
            return std::formatter<std::string_view>::format(
              std::format("{:.{}f}", number.value, number.decimals), context
            );
        }
        const std::string_view text(buffer.data(), static_cast<usize>(written.ptr - buffer.data()));
        return std::formatter<std::string_view>::format(text, context);
    }
};

namespace {

    /// <summary>
    /// Appends the overlay text of 'context' to 'text'. Every segment formats straight into 'text' instead of
    /// through a temporary string (only the two frame memory sizes are short strings first), so a buffer whose
    /// capacity already holds the text does not grow and the frame time, statistics and checks allocate nothing.
    /// </summary>
    void append_sample(std::string &text, const engine_context &context) {
        auto out = std::back_inserter(text);
        if (context.time != nullptr) {
            const engine_time &time = *context.time;
            std::format_to(
              out,
              "frame {} | t {} s | dt {} ms | fixed {} step(s) @ {} Hz | alpha {}",
              time.frameIndex,
              fixed_decimals{time.time, 3},
              fixed_decimals{static_cast<f64>(time.deltaTime) * 1000.0, 2},
              time.fixedStepsThisFrame,
              fixed_decimals{time.fixedDeltaTime > 0.0f ? 1.0 / static_cast<f64>(time.fixedDeltaTime) : 0.0, 1},
              fixed_decimals{time.interpolationAlpha, 2}
            );
            if (time.droppedFixedTime) {
                text += " | DROPPED";
            }
        }
        if (context.stats != nullptr && context.stats->sample_count() > 0) {
            const frame_sample &sample = context.stats->latest();
            // frameMilliseconds is measured after the pacer sleep: the CPU's own share is what is left without it.
            const f32 cpuMilliseconds = std::max(sample.frameMilliseconds - sample.pacerSleepMilliseconds, 0.0f);
            std::format_to(
              out,
              "\ncpu {} ms | frame {} ms (avg {}) | submit {} ms | sleep {} ms | jobs {}",
              fixed_decimals{cpuMilliseconds, 2},
              fixed_decimals{sample.frameMilliseconds, 2},
              fixed_decimals{context.stats->average_frame_milliseconds(60), 2},
              fixed_decimals{sample.submitMilliseconds, 2},
              fixed_decimals{sample.pacerSleepMilliseconds, 2},
              sample.jobsExecuted
            );
            // The managed figure stays on the counters line (minimal chrome): the bytes the main thread allocated
            // on the managed heap this frame (exact, so a one-object-per-frame leak shows), the heap size in whole
            // KiB and the collections this frame. Every field is 0 without a ready script host or in a no-scripting
            // build.
            std::format_to(
              out,
              " | managed {} B/frame | heap {} KiB | GC {} ({} full)",
              sample.managedAllocatedBytes,
              sample.managedHeapBytes / KIB,
              sample.managedCollections,
              sample.managedFullCollections
            );
            text += "\nphases:";
            for (u32 index = 0; index < ecs::SYSTEM_PHASE_COUNT; ++index) {
                const f32 milliseconds = sample.phaseMilliseconds[index];
                if (milliseconds <= 0.0f) {
                    continue;
                }
                const std::string_view phaseName = conjure::engine::to_string(static_cast<ecs::system_phase>(index));
                std::format_to(out, " {} {}", phaseName, fixed_decimals{milliseconds, 2});
            }
        }
        if (context.frameMemory != nullptr) {
            const frame_memory_stats memory = context.frameMemory->stats();
            std::format_to(
              out,
              "\nframe memory {} / {} (overflows {})",
              core::str::format_bytes(memory.highWaterBytes),
              core::str::format_bytes(memory.capacityBytes),
              memory.overflowCount
            );
        }
        if (context.checks != nullptr && context.checks->record_count() > 0) {
            std::format_to(
              out,
              "\nchecks {} recorded, {} failed",
              context.checks->record_count(),
              context.checks->failed_count()
            );
        }
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

debug_overlay_layer::debug_overlay_layer() :
    layer("debug_overlay") {}

debug_overlay_layer::~debug_overlay_layer() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

void debug_overlay_layer::on_imgui(engine_context &context) {
    CONJURE_UNUSED(context);
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    if (!mVisible || mText.empty() || ImGui::GetCurrentContext() == nullptr || !ImGui::GetIO().Fonts->IsBuilt()) {
        return;
    }
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
      | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav
      | ImGuiWindowFlags_NoInputs;
    ImGui::SetNextWindowPos(ImVec2(8.0f, 8.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.6f);
    if (ImGui::Begin("##conjure_debug_overlay", nullptr, flags)) {
        ImGui::TextUnformatted(mText.c_str(), mText.c_str() + mText.size());
    }
    ImGui::End();
#endif
}

void debug_overlay_layer::on_frame_end(engine_context &context) {
    ++mFramesSeen;
    // Formatted into the buffer of the last frame, which keeps its capacity: the text of a frame no longer than an
    // earlier one needs no new buffer.
    mText.clear();
    append_sample(mText, context);
    if (mLogIntervalFrames != 0 && mFramesSeen % mLogIntervalFrames == 0) {
        CONJURE_LOG_INFO(LOG_ENGINE, "{}", mText);
    }
}

std::string debug_overlay_layer::format_sample(const engine_context &context) {
    std::string text = {};
    append_sample(text, context);
    return text;
}

#endif
