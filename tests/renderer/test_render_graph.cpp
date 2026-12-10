#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "renderer_test_support.h"

#include "renderer/frame_resources.h"
#include "renderer/framebuffer_cache.h"
#include "renderer/gpu_types.h"
#include "renderer/render_graph.h"
#include "renderer/timer_ring.h"
#include "renderer/transient_pool.h"
#include "rhi/backends/null/null_device.h"

#include "conjure/renderer/limits.h"
#include "conjure/renderer/renderer.h"

#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/null_device_stats.h"
#include "conjure/rhi/texture_format.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The render graph (docs/design/02_renderer.md R3, 2.7, 10 "test_render_graph"): declaration
// order is execution order, dead passes are culled backwards, validation rejects reads before
// writes, lifetimes are computed over the live passes and transients come from the pool. The
// timer_ring execute() drives is covered here as well (02_renderer.md 3.1 step 1).

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// A pass whose declarations come from a lambda and whose execution appends its name to a log.
    /// </summary>
    class scripted_pass final : public render_pass {
        private:
            std::string mName = {};
            std::function<void(pass_builder &)> mSetup = {};
            std::function<void(pass_context &)> mExecute = {};
            std::vector<std::string> *mLog = nullptr;

        public:
            scripted_pass(
              std::string name,
              std::vector<std::string> &log,
              std::function<void(pass_builder &)> setup,
              std::function<void(pass_context &)> execute = {}
            ) :
                mName(std::move(name)),
                mSetup(std::move(setup)),
                mExecute(std::move(execute)),
                mLog(&log) {}

            ~scripted_pass() override = default;

            [[nodiscard]] const char *name() const noexcept override {
                return mName.c_str();
            }

            void setup(pass_builder &builder) override {
                mSetup(builder);
            }

            void execute(pass_context &context) override {
                if (mLog != nullptr) {
                    mLog->push_back(mName);
                }
                if (mExecute) {
                    mExecute(context);
                }
            }

            /// <summary>
            /// Stops appending to the log (the allocation gate must not measure the test's own strings).
            /// </summary>
            void mute() noexcept {
                mLog = nullptr;
            }
    };

    struct graph_fixture {
        std::unique_ptr<rhi::device> device = nullptr;
        std::unique_ptr<framebuffer_cache> framebuffers = nullptr;
        std::unique_ptr<transient_pool> pool = nullptr;
        nvrhi::TextureHandle target = nullptr;
        nvrhi::BufferHandle buffer = nullptr;
        nvrhi::CommandListHandle commandList = nullptr;
        gpu::view_constants constants = {};
        render_stats stats = {};
        std::vector<std::string> log = {};
        render_graph graph = {};

        graph_fixture() :
            graph_fixture(renderer_support::make_device()) {}

        /// <summary>
        /// Over the given device: the allocation gate passes the raw null device (no validation layer).
        /// </summary>
        explicit graph_fixture(std::unique_ptr<rhi::device> fixtureDevice) :
            device(std::move(fixtureDevice)) {
            nvrhi::IDevice &native = *device->native_device();
            framebuffers = std::make_unique<framebuffer_cache>(native);
            pool = std::make_unique<transient_pool>(native, framebuffers.get());
            nvrhi::TextureDesc desc = {};
            desc.width = 64;
            desc.height = 32;
            desc.format = nvrhi::Format::SRGBA8_UNORM;
            desc.isRenderTarget = true;
            desc.initialState = nvrhi::ResourceStates::RenderTarget;
            desc.keepInitialState = true;
            desc.debugName = "graph_target";
            target = native.createTexture(desc);
            REQUIRE(target != nullptr);
            nvrhi::BufferDesc bufferDesc = {};
            bufferDesc.byteSize = 256;
            bufferDesc.canHaveUAVs = true;
            bufferDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
            bufferDesc.keepInitialState = true;
            bufferDesc.debugName = "graph_buffer";
            buffer = native.createBuffer(bufferDesc);
            REQUIRE(buffer != nullptr);
            commandList = native.createCommandList();
            REQUIRE(commandList != nullptr);
        }

        ~graph_fixture() {
            graph.reset();
            pool.reset();
            framebuffers.reset();
        }

        graph_fixture(const graph_fixture &) = delete;
        graph_fixture &operator=(const graph_fixture &) = delete;

        void run(u64 frameIndex = 1) {
            graph.compile(*pool, frameIndex);
            stats.reset();
            commandList->open();
            graph.execute(*commandList, *framebuffers, constants, stats, nullptr);
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            device->native_device()->executeCommandLists(&list, 1);
            pool->end_frame(frameIndex);
        }
    };

    [[nodiscard]] graph_texture_desc colour_desc(const char *name = "colour") {
        graph_texture_desc desc = {};
        desc.width = 64;
        desc.height = 32;
        desc.format = rhi::texture_format::RGBA16_FLOAT;
        desc.isRenderTarget = true;
        desc.debugName = name;
        return desc;
    }
}

TEST_SUITE("renderer/render_graph") {

    TEST_CASE("render_graph - passes execute in declaration order and transients flow between them") {
        graph_fixture fixture = {};
        fixture.device->reset_null_stats();   // the null device stores marker names only once asked
        graph_resource hdr = INVALID_GRAPH_RESOURCE;
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        CHECK(fixture.graph.is_imported(target));
        nvrhi::ITexture *seenInB = nullptr;
        nvrhi::IFramebuffer *framebufferA = nullptr;
        scripted_pass a("a", fixture.log, [&](pass_builder &builder) {
            hdr = builder.create_texture(colour_desc("hdr"));
            builder.colour_target(hdr, 0);
            builder.write(hdr);
        }, [&](pass_context &context) {
            framebufferA = context.framebuffer();
            CHECK(context.texture(hdr) != nullptr);
            CHECK(&context.view_constants() == &fixture.constants);
            ++context.stats().drawCalls;
        });
        scripted_pass b("b", fixture.log, [&](pass_builder &builder) {
            builder.read(hdr);
            builder.colour_target(target, 0);
            builder.write(target);
        }, [&](pass_context &context) {
            seenInB = context.texture(hdr);
            CHECK(context.framebuffer() != nullptr);
            CHECK(context.framebuffer() != framebufferA);
        });
        fixture.graph.add_pass(a);
        fixture.graph.add_pass(b);
        CHECK(fixture.graph.pass_count() == 2);
        CHECK(fixture.graph.resource_count() == 1);   // hdr is created during setup
        fixture.run();
        CHECK(fixture.graph.resource_count() == 2);
        CHECK(fixture.log == std::vector<std::string>{"a", "b"});
        CHECK(fixture.graph.is_pass_live(0));
        CHECK(fixture.graph.is_pass_live(1));
        CHECK_FALSE(fixture.graph.is_pass_live(2));
        CHECK(fixture.stats.passesExecuted == 2);
        CHECK(fixture.stats.passesCulled == 0);
        CHECK(fixture.stats.drawCalls == 1);
        REQUIRE(fixture.stats.passNames.size() == 2);
        CHECK(std::string(fixture.stats.passNames[0]) == "a");
        CHECK(std::string(fixture.stats.passNames[1]) == "b");
        CHECK(fixture.graph.executed_names().size() == 2);
        CHECK(framebufferA != nullptr);
        CHECK(seenInB != nullptr);
        CHECK(seenInB == fixture.graph.texture(hdr));
        CHECK(fixture.graph.texture(target) == fixture.target.Get());
        CHECK(fixture.graph.buffer(hdr) == nullptr);
        CHECK(fixture.graph.texture(INVALID_GRAPH_RESOURCE) == nullptr);
        CHECK_FALSE(fixture.graph.is_imported(hdr));
        CHECK(fixture.graph.live_transient_count() == 1);
        usize first = 9;
        usize last = 9;
        CHECK(fixture.graph.lifetime(hdr, first, last));
        CHECK(first == 0);
        CHECK(last == 1);
        CHECK(fixture.graph.lifetime(target, first, last));
        CHECK(first == 1);
        CHECK(last == 1);
        CHECK_FALSE(fixture.graph.lifetime(INVALID_GRAPH_RESOURCE, first, last));
        // Markers wrap each executed pass.
        const std::optional<rhi::null_device_stats> nullStats = fixture.device->null_stats();
        REQUIRE(nullStats.has_value());
        CHECK(nullStats->markersBegun == 2);
        CHECK(nullStats->markersEnded == 2);
        REQUIRE(nullStats->markerNames.size() == 2);
        CHECK(nullStats->markerNames[0] == "a");
        CHECK(nullStats->markerNames[1] == "b");
    }

    TEST_CASE(
      "render_graph - a pass whose writes nobody reads is culled unless it writes an import or has a side effect"
    ) {
        graph_fixture fixture = {};
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        const graph_resource persistent = fixture.graph.import_buffer(fixture.buffer, "persistent");
        graph_resource unused = INVALID_GRAPH_RESOURCE;
        graph_resource chainA = INVALID_GRAPH_RESOURCE;
        graph_resource chainB = INVALID_GRAPH_RESOURCE;
        scripted_pass dead("dead", fixture.log, [&](pass_builder &builder) {
            unused = builder.create_texture(colour_desc("unused"));
            builder.write(unused);
        });
        scripted_pass deadChainStart("dead_chain_start", fixture.log, [&](pass_builder &builder) {
            chainA = builder.create_texture(colour_desc("chain_a"));
            builder.write(chainA);
        });
        scripted_pass deadChainEnd("dead_chain_end", fixture.log, [&](pass_builder &builder) {
            builder.read(chainA);
            chainB = builder.create_texture(colour_desc("chain_b"));
            builder.write(chainB);
        });
        scripted_pass sideEffect("side_effect", fixture.log, [&](pass_builder &builder) {
            builder.side_effect();
        });
        scripted_pass importWriter("import_writer", fixture.log, [&](pass_builder &builder) {
            builder.write(persistent);
        });
        scripted_pass live("live", fixture.log, [&](pass_builder &builder) {
            builder.read(persistent);
            builder.colour_target(target, 0);
            builder.write(target);
        });
        fixture.graph.add_pass(dead);
        fixture.graph.add_pass(deadChainStart);
        fixture.graph.add_pass(deadChainEnd);
        fixture.graph.add_pass(sideEffect);
        fixture.graph.add_pass(importWriter);
        fixture.graph.add_pass(live);
        fixture.run();
        CHECK(fixture.log == std::vector<std::string>{"side_effect", "import_writer", "live"});
        CHECK(fixture.stats.passesExecuted == 3);
        CHECK(fixture.stats.passesCulled == 3);
        CHECK_FALSE(fixture.graph.is_pass_live(0));
        CHECK_FALSE(fixture.graph.is_pass_live(1));
        CHECK_FALSE(fixture.graph.is_pass_live(2));
        CHECK(fixture.graph.is_pass_live(3));
        CHECK(fixture.graph.is_pass_live(4));
        CHECK(fixture.graph.is_pass_live(5));
        // Culled passes allocate nothing.
        CHECK(fixture.graph.live_transient_count() == 0);
        CHECK(fixture.graph.texture(unused) == nullptr);
        CHECK(fixture.graph.texture(chainB) == nullptr);
        usize first = 0;
        usize last = 0;
        CHECK_FALSE(fixture.graph.lifetime(unused, first, last));
        CHECK(fixture.graph.lifetime(persistent, first, last));
        CHECK(first == 4);
        CHECK(last == 5);
        CHECK(fixture.pool->textures_created() == 0);
    }

    TEST_CASE("render_graph - a read before any write invalidates the pass with an ERROR and an assertion") {
        graph_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        graph_resource never = INVALID_GRAPH_RESOURCE;
        scripted_pass declarer("declarer", fixture.log, [&](pass_builder &builder) {
            never = builder.create_texture(colour_desc("never_written"));
            builder.write(target);
        });
        scripted_pass early("early_reader", fixture.log, [&](pass_builder &builder) {
            builder.read(never);
            builder.write(target);
        });
        scripted_pass unknown("unknown_reader", fixture.log, [&](pass_builder &builder) {
            builder.read(static_cast<graph_resource>(1234));
            builder.write(target);
        });
        scripted_pass unknownWriter("unknown_writer", fixture.log, [&](pass_builder &builder) {
            builder.write(static_cast<graph_resource>(4321));
            builder.side_effect();
        });
        scripted_pass fine("fine", fixture.log, [&](pass_builder &builder) {
            builder.write(target);
        });
        fixture.graph.add_pass(declarer);
        fixture.graph.add_pass(early);
        fixture.graph.add_pass(unknown);
        fixture.graph.add_pass(unknownWriter);
        fixture.graph.add_pass(fine);
        {
            expect_assert asserts = {};
            fixture.run();
            CHECK(asserts.count() == (CONJURE_ASSERTS_ENABLED ? 3u : 0u));
        }
        CHECK(fixture.log == std::vector<std::string>{"declarer", "fine"});
        CHECK(fixture.stats.passesExecuted == 2);
        CHECK(fixture.stats.passesCulled == 3);
        CHECK(logs.count(core::log_level::ERR) == 3);
        CHECK(logs.contains(core::log_level::ERR, "early_reader"));
        CHECK(logs.contains(core::log_level::ERR, "before any pass wrote it"));
        CHECK(logs.contains(core::log_level::ERR, "unknown_reader"));
        CHECK(logs.contains(core::log_level::ERR, "unknown_writer"));
        // A transient written by an earlier pass is a valid read, even across a culled pass.
        fixture.graph.reset();
        fixture.log.clear();
        const graph_resource targetAgain = fixture.graph.import_texture(fixture.target, "target");
        graph_resource written = INVALID_GRAPH_RESOURCE;
        scripted_pass writer("writer", fixture.log, [&](pass_builder &builder) {
            written = builder.create_texture(colour_desc("written"));
            builder.write(written);
        });
        scripted_pass culled("culled", fixture.log, [&](pass_builder &builder) {
            builder.read(written);
            static_cast<void>(builder.create_texture(colour_desc("nothing")));
        });
        scripted_pass reader("reader", fixture.log, [&](pass_builder &builder) {
            builder.read(written);
            builder.write(targetAgain);
        });
        fixture.graph.add_pass(writer);
        fixture.graph.add_pass(culled);
        fixture.graph.add_pass(reader);
        fixture.run(2);
        CHECK(fixture.log == std::vector<std::string>{"writer", "reader"});
        CHECK(logs.count(core::log_level::ERR) == 3);
    }

    TEST_CASE("render_graph - reset forgets passes and resources and a rebuilt frame reuses the pooled transients") {
        graph_fixture fixture = {};
        graph_resource hdr = INVALID_GRAPH_RESOURCE;
        // Passes are non-owning: the graph is rebuilt from the same objects every frame.
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        scripted_pass x("x", fixture.log, [&](pass_builder &builder) {
            hdr = builder.create_texture(colour_desc("hdr"));
            builder.write(hdr);
            builder.colour_target(hdr, 0);
        }, [](pass_context &context) {
            CHECK(context.framebuffer() != nullptr);
        });
        scripted_pass y("y", fixture.log, [&](pass_builder &builder) {
            builder.read(hdr);
            builder.write(target);
            builder.colour_target(target, 0);
        }, [](pass_context &context) {
            CHECK(context.framebuffer() != nullptr);
        });
        fixture.graph.add_pass(x);
        fixture.graph.add_pass(y);
        fixture.run(1);
        CHECK(fixture.pool->textures_created() == 1);
        nvrhi::ITexture *firstTexture = fixture.graph.texture(hdr);
        CHECK(fixture.framebuffers->size() == 2);

        fixture.graph.reset();
        CHECK(fixture.graph.pass_count() == 0);
        CHECK(fixture.graph.resource_count() == 0);
        CHECK(fixture.graph.live_transient_count() == 0);
        const graph_resource targetAgain = fixture.graph.import_texture(fixture.target, "target");
        CHECK(targetAgain == target);
        fixture.graph.add_pass(x);
        fixture.graph.add_pass(y);
        fixture.log.clear();
        fixture.run(2);
        CHECK(fixture.log == std::vector<std::string>{"x", "y"});
        CHECK(fixture.pool->textures_created() == 1);
        CHECK(fixture.graph.texture(hdr) == firstTexture);
        CHECK(fixture.framebuffers->size() == 2);
        CHECK(fixture.framebuffers->hits() >= 2);
    }

    TEST_CASE("render_graph - a graph rebuilt from the same passes allocates nothing after its first frame") {
        // reset() keeps the pass entries and their declaration vectors, compile keeps its scratch
        // and the pool hands back the same transients, so the per-view graph of a steady-state frame
        // never touches the heap (renderer.null_frame_10k, allocs 0).
        graph_fixture fixture(renderer_support::make_raw_device());
        graph_resource hdr = INVALID_GRAPH_RESOURCE;
        graph_resource target = INVALID_GRAPH_RESOURCE;
        scripted_pass x("x", fixture.log, [&](pass_builder &builder) {
            hdr = builder.create_texture(colour_desc("hdr"));
            builder.write(hdr);
            builder.colour_target(hdr, 0);
        });
        scripted_pass y("y", fixture.log, [&](pass_builder &builder) {
            builder.read(hdr);
            builder.write(target);
            builder.colour_target(target, 0);
        });
        scripted_pass dead("dead", fixture.log, [&](pass_builder &builder) {
            builder.read(hdr);
            builder.write(builder.create_texture(colour_desc("unused")));
        });
        const auto frame = [&](u64 frameIndex) {
            fixture.graph.reset();
            target = fixture.graph.import_texture(fixture.target, "target");
            fixture.graph.add_pass(x);
            fixture.graph.add_pass(y);
            fixture.graph.add_pass(dead);
            fixture.graph.compile(*fixture.pool, frameIndex);
            fixture.stats.reset();
            fixture.commandList->open();
            fixture.graph.execute(
              *fixture.commandList,
              *fixture.framebuffers,
              fixture.constants,
              fixture.stats,
              nullptr
            );
            fixture.commandList->close();
            nvrhi::ICommandList *list = fixture.commandList.Get();
            fixture.device->native_device()->executeCommandLists(&list, 1);
            fixture.pool->end_frame(frameIndex);
        };
        frame(1);
        frame(2);
        CHECK(fixture.stats.passesExecuted == 2);
        CHECK(fixture.stats.passesCulled == 1);
        CHECK(fixture.log == std::vector<std::string>{"x", "y", "x", "y"});
        // The scripted passes' own log strings are not under test (the MSVC Debug runtime gives every
        // std::string an iterator-debugging allocation).
        x.mute();
        y.mute();
        dead.mute();

        CONJURE_CHECK_NO_ALLOCATIONS(for (u64 frameIndex = 3; frameIndex <= 10; ++frameIndex) { frame(frameIndex); });
        CHECK(fixture.stats.passesExecuted == 2);
        CHECK(fixture.stats.passesCulled == 1);
        CHECK(fixture.graph.pass_count() == 3);
        CHECK(fixture.pool->textures_created() == 1);
    }

    TEST_CASE("timer_ring - queries are created for every slot when first needed, never at a steady pass count") {
        // An idle ring takes nothing from the device's timer-query budget (NVRHI's default is 256 per
        // device, shared by every renderer on it); the first frame that needs more queries than any
        // frame before it creates them for every slot at once, so the next frames (the other slots)
        // create none and a steady pass count is allocation-free from its second frame.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();   // allocation gate below
        nvrhi::IDevice &native = *device->native_device();
        const auto created = [&]() {
            return device->null_stats().value().timerQueriesCreated;
        };
        timer_ring ring(native);
        CHECK(ring.query_count() == 0);
        CHECK(created() == 0);

        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const auto frame = [&](u32 passCount) {
            ring.begin_frame();
            commandList->open();
            for (u32 pass = 0; pass < passCount; ++pass) {
                ring.begin(*commandList, "pass");
                ring.end(*commandList);
            }
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        frame(5);
        CHECK(created() == 5 * timer_ring::FRAME_COUNT);
        CHECK(ring.query_count() == 5 * timer_ring::FRAME_COUNT);
        for (usize index = 1; index < timer_ring::FRAME_COUNT; ++index) {
            frame(5);
        }
        CHECK(created() == 5 * timer_ring::FRAME_COUNT);
        CHECK(ring.resolved().empty());         // the slot of frame 1 comes round with frame FRAME_COUNT + 1
        frame(5);
        CHECK(ring.resolved().size() == 5);
        CONJURE_CHECK_NO_ALLOCATIONS(frame(5));
        CHECK(created() == 5 * timer_ring::FRAME_COUNT);

        // More passes grow every slot once; fewer passes reuse what is there.
        frame(7);
        CHECK(created() == 7 * timer_ring::FRAME_COUNT);
        frame(3);
        frame(7);
        CHECK(created() == 7 * timer_ring::FRAME_COUNT);
        for (usize index = 2; index < timer_ring::FRAME_COUNT; ++index) {
            frame(1);
        }
        CHECK(ring.resolved().size() == 7);     // the first seven-pass frame, FRAME_COUNT begin_frames ago

        // The per-frame cap bounds what one renderer can take from the budget.
        frame(timer_ring::MAX_QUERIES_PER_FRAME + 20);
        CHECK(created() == timer_ring::MAX_QUERIES_PER_FRAME * timer_ring::FRAME_COUNT);
        for (usize index = 1; index < timer_ring::FRAME_COUNT; ++index) {
            frame(timer_ring::MAX_QUERIES_PER_FRAME + 20);
        }
        frame(1);
        CHECK(ring.resolved().size() == timer_ring::MAX_QUERIES_PER_FRAME);
        CHECK(created() == timer_ring::MAX_QUERIES_PER_FRAME * timer_ring::FRAME_COUNT);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - code sweep A6-1 timer_ring resets a query that was not ready before its slot reuses it") {
        // A query found not ready was skipped without a reset, and the same begin_frame made its slot current, so
        // that frame's first begin() began a query still started: NVRHI Vulkan's assert(!query->started) aborts a
        // Debug run there, and the null device reports it as an ERROR. The raw device: no validation layer between
        // the ring and the null device, whose deferral stands in for a GPU that has not finished the frame.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();
        nvrhi::IDevice &native = *device->native_device();
        rhi::null_backend::null_device &nullDevice =
          CONJURE_REQUIRE_NOT_NULL(dynamic_cast<rhi::null_backend::null_device *>(&native));
        timer_ring ring(native);
        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const render_target_id target = render_target_id::from_u64(0x0000000100000003ull);
        const auto frame = [&]() {
            ring.begin_frame();
            commandList->open();
            ring.set_target(target);
            ring.begin(*commandList, "pass");
            ring.end(*commandList);
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        for (usize index = 0; index < timer_ring::FRAME_COUNT; ++index) {
            frame();
        }

        // The first frame's slot comes round with its query not ready: untimed, reset and begun again.
        nullDevice.defer_timer_queries(1);
        frame();
        CHECK(ring.resolved().empty());
        CHECK_FALSE(ring.whole());
        REQUIRE(ring.incomplete().size() == 1);
        CHECK(ring.incomplete()[0] == target);
        CHECK(logs.count(core::log_level::ERR) == 0);

        // The query it began again resolves a whole ring later, as every other one does.
        for (usize index = 1; index < timer_ring::FRAME_COUNT; ++index) {
            frame();
            CHECK(ring.resolved().size() == 1);
        }
        frame();
        CHECK(ring.resolved().size() == 1);
        CHECK(ring.whole());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("timer_ring - each resolved timing names the target of the view whose passes it timed") {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();
        nvrhi::IDevice &native = *device->native_device();
        timer_ring ring(native);
        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const render_target_id scene = render_target_id::from_u64(0x0000000100000003ull);
        const render_target_id game = render_target_id::from_u64(0x0000000200000007ull);
        // Two views of two passes, then a pass of the swapchain's (no target).
        const auto frame = [&]() {
            ring.begin_frame();
            commandList->open();
            ring.set_target(scene);
            ring.begin(*commandList, "sprites");
            ring.end(*commandList);
            ring.begin(*commandList, "tonemap");
            ring.end(*commandList);
            ring.set_target(game);
            ring.begin(*commandList, "sprites");
            ring.end(*commandList);
            ring.set_target(render_target_id());
            ring.begin(*commandList, "blit");
            ring.end(*commandList);
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        for (usize index = 0; index <= timer_ring::FRAME_COUNT; ++index) {
            frame();
        }
        const std::span<const pass_timing> resolved = ring.resolved();
        REQUIRE(resolved.size() == 4);
        CHECK(resolved[0].target == scene);
        CHECK(resolved[1].target == scene);
        CHECK(resolved[2].target == game);
        CHECK_FALSE(resolved[3].target.is_valid());
        CHECK(std::string_view(resolved[2].name) == "sprites");
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("timer_ring - a pass past the per-frame cap leaves its view's target incomplete in that frame") {
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();
        nvrhi::IDevice &native = *device->native_device();
        timer_ring ring(native);
        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const render_target_id scene = render_target_id::from_u64(0x0000000100000003ull);
        const render_target_id game = render_target_id::from_u64(0x0000000200000007ull);
        // The game's view takes every query of the frame; the scene's passes after it go untimed.
        const auto frame = [&](u32 gamePasses, u32 scenePasses) {
            ring.begin_frame();
            commandList->open();
            ring.set_target(game);
            for (u32 pass = 0; pass < gamePasses; ++pass) {
                ring.begin(*commandList, "game");
                ring.end(*commandList);
            }
            ring.set_target(scene);
            for (u32 pass = 0; pass < scenePasses; ++pass) {
                ring.begin(*commandList, "scene");
                ring.end(*commandList);
            }
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        frame(timer_ring::MAX_QUERIES_PER_FRAME, 3);
        for (usize index = 0; index < timer_ring::FRAME_COUNT; ++index) {
            frame(1, 1);
        }
        // The cap frame comes round: its scene passes went untimed, its game ones were all timed.
        CHECK(ring.resolved().size() == timer_ring::MAX_QUERIES_PER_FRAME);
        CHECK_FALSE(ring.whole());
        REQUIRE(ring.incomplete().size() == 1);
        CHECK(ring.incomplete()[0] == scene);
        // A frame within the cap comes round whole.
        frame(1, 1);
        CHECK(ring.whole());
        CHECK(ring.incomplete().empty());
        CHECK(ring.resolved().size() == 2);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("resolve_view_gpu - a view's time is its target's timings summed, timed only measured and with every "
              "untimed target named") {
        const render_target_id scene = render_target_id::from_u64(0x0000000100000003ull);
        const render_target_id game = render_target_id::from_u64(0x0000000200000007ull);
        const render_target_id idle = render_target_id::from_u64(0x0000000300000009ull);
        const std::array<pass_timing, 4> timings = {{
            {"sprites", 1.5f, scene},
            {"sprites", 2.0f, game},
            {"tonemap", 0.25f, scene},
            {"blit", 0.5f, render_target_id()},
        }};
        std::array<view_stats, 4> views = {};
        views[0].target = scene;
        views[1].target = game;
        views[2].target = idle;
        views[3].target = render_target_id();
        const auto resolve = [&](
          std::span<const render_target_id> incomplete,
          bool everyIncompleteNamed,
          bool measured
        ) {
            resolve_view_gpu(views, timings, incomplete, everyIncompleteNamed, measured);
        };
        // Measured, nothing untimed: each view its own target's passes, the swapchain's its own, a view no pass named
        // none.
        resolve({}, true, true);
        CHECK(views[0].gpuTimed);
        CHECK(views[0].gpuMilliseconds == doctest::Approx(1.75f));
        CHECK(views[1].gpuTimed);
        CHECK(views[1].gpuMilliseconds == doctest::Approx(2.0f));
        CHECK_FALSE(views[2].gpuTimed);
        CHECK(views[2].gpuMilliseconds == 0.0f);
        CHECK(views[3].gpuTimed);
        CHECK(views[3].gpuMilliseconds == doctest::Approx(0.5f));
        // Resolved again: the sums are set, never added to the last ones.
        resolve({}, true, true);
        CHECK(views[0].gpuMilliseconds == doctest::Approx(1.75f));
        // A target with a pass untimed in that frame: its view has no time (never a partial sum), the others theirs.
        const std::array<render_target_id, 1> partial = {game};
        resolve(partial, true, true);
        CHECK_FALSE(views[1].gpuTimed);
        CHECK(views[1].gpuMilliseconds == 0.0f);
        CHECK(views[0].gpuTimed);
        CHECK(views[0].gpuMilliseconds == doctest::Approx(1.75f));
        // More targets untimed than the ring could name: no view is timed.
        resolve({}, false, true);
        for (const view_stats &view : views) {
            CHECK_FALSE(view.gpuTimed);
            CHECK(view.gpuMilliseconds == 0.0f);
        }
        // A device that does not measure (the null device's zeros): none either.
        resolve({}, true, false);
        for (const view_stats &view : views) {
            CHECK_FALSE(view.gpuTimed);
            CHECK(view.gpuMilliseconds == 0.0f);
        }
    }

    TEST_CASE("regression - real-window v13-1: a frame is read only once none of its command lists can be in flight") {
        // With the CPU ahead (vsync, the editor at rest), up to MAX_FRAMES_IN_FLIGHT frames' command lists are in
        // flight at once (three submitted, one being recorded). A ring shorter than that reads frame N while its
        // command lists can still be on the GPU, so its queries can be unready and the views they time lose their GPU
        // time: the probable cause of real-window v13 item 1, the Scene view's stats chip losing its GPU time (not
        // reproduced; a real-window recheck is owed). The ring holds a slot for each frame in flight, so frame N is
        // read when frame N + MAX_FRAMES_IN_FLIGHT begins, never earlier.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();
        nvrhi::IDevice &native = *device->native_device();
        timer_ring ring(native);
        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const auto frame = [&](u32 passCount) {
            ring.begin_frame();
            commandList->open();
            for (u32 pass = 0; pass < passCount; ++pass) {
                ring.begin(*commandList, "pass");
                ring.end(*commandList);
            }
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        // Frame 1 times two passes, the frames after it one each: a resolved frame of two passes is frame 1.
        frame(2);
        for (u32 later = 1; later < MAX_FRAMES_IN_FLIGHT; ++later) {
            CAPTURE(later);
            frame(1);
            // Frame 1 may still be in flight while frame 1 + 'later' is recorded: it is not read yet.
            CHECK(ring.resolved().size() != 2);
        }
        frame(1);
        CHECK(ring.resolved().size() == 2);
        CHECK(ring.whole());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("regression - real-window v13-1: a pass another view left untimed keeps a view's own GPU time") {
        // The renderer handed resolve_view_gpu timer_ring::whole(), false whenever any target had a pass untimed: one
        // view past the per-frame cap took every other view's GPU time away. A view loses its time only to a pass of
        // its own; every view loses it only when the ring could not name every target that had one.
        log_capture logs = {};
        std::unique_ptr<rhi::device> device = renderer_support::make_raw_device();
        nvrhi::IDevice &native = *device->native_device();
        timer_ring ring(native);
        nvrhi::CommandListHandle commandList = native.createCommandList();
        REQUIRE(commandList != nullptr);
        const render_target_id scene = render_target_id::from_u64(0x0000000100000003ull);
        const render_target_id game = render_target_id::from_u64(0x0000000200000007ull);
        // The Scene view's three passes first; the Game view's run past the cap.
        const auto frame = [&](u32 gamePasses) {
            ring.begin_frame();
            commandList->open();
            ring.set_target(scene);
            for (u32 pass = 0; pass < 3; ++pass) {
                ring.begin(*commandList, "scene");
                ring.end(*commandList);
            }
            ring.set_target(game);
            for (u32 pass = 0; pass < gamePasses; ++pass) {
                ring.begin(*commandList, "game");
                ring.end(*commandList);
            }
            commandList->close();
            nvrhi::ICommandList *list = commandList.Get();
            native.executeCommandLists(&list, 1);
        };
        frame(timer_ring::MAX_QUERIES_PER_FRAME);
        for (usize index = 0; index < timer_ring::FRAME_COUNT; ++index) {
            frame(1);
        }
        // The cap frame comes round: not whole, its only incomplete target the game's, and that one named.
        REQUIRE(ring.resolved().size() == timer_ring::MAX_QUERIES_PER_FRAME);
        CHECK_FALSE(ring.whole());
        CHECK(ring.is_every_incomplete_named());
        REQUIRE(ring.incomplete().size() == 1);
        CHECK(ring.incomplete()[0] == game);
        std::array<view_stats, 2> views = {};
        views[0].target = scene;
        views[1].target = game;
        // Through the call the renderer resolves them with, on a device that measures: the scene keeps its time, the
        // game has none.
        ring.resolve_views(views, true);
        CHECK(views[0].gpuTimed);
        CHECK_FALSE(views[1].gpuTimed);
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("render_graph - two live transients of the same description get distinct textures within a frame") {
        graph_fixture fixture = {};
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        graph_resource first = INVALID_GRAPH_RESOURCE;
        graph_resource second = INVALID_GRAPH_RESOURCE;
        graph_resource bufferResource = INVALID_GRAPH_RESOURCE;
        scripted_pass producer("producer", fixture.log, [&](pass_builder &builder) {
            first = builder.create_texture(colour_desc("first"));
            second = builder.create_texture(colour_desc("second"));
            graph_buffer_desc bufferDesc = {};
            bufferDesc.byteSize = 1024;
            bufferDesc.structStride = 16;
            bufferDesc.isUnorderedAccess = true;
            bufferResource = builder.create_buffer(bufferDesc);
            builder.write(first);
            builder.write(second);
            builder.write(bufferResource);
        });
        scripted_pass consumer("consumer", fixture.log, [&](pass_builder &builder) {
            builder.read(first);
            builder.read(second);
            builder.read(bufferResource);
            builder.write(target);
            builder.colour_target(target, 0);
        });
        fixture.graph.add_pass(producer);
        fixture.graph.add_pass(consumer);
        fixture.run();
        CHECK(fixture.graph.texture(first) != nullptr);
        CHECK(fixture.graph.texture(second) != nullptr);
        CHECK(fixture.graph.texture(first) != fixture.graph.texture(second));
        CHECK(fixture.graph.buffer(bufferResource) != nullptr);
        CHECK(fixture.graph.texture(bufferResource) == nullptr);
        CHECK(fixture.graph.live_transient_count() == 2);
        CHECK(fixture.pool->textures_created() == 2);
        CHECK(fixture.pool->buffers_created() == 1);
        CHECK(fixture.log.size() == 2);
    }

    TEST_CASE("regression - a transient the device refuses skips its passes with an ERROR and no assertion") {
        graph_fixture fixture = {};
        log_capture logs = {};
        logs.allow_errors();
        const graph_resource target = fixture.graph.import_texture(fixture.target, "target");
        graph_resource refused = INVALID_GRAPH_RESOURCE;
        scripted_pass producer("producer", fixture.log, [&](pass_builder &builder) {
            graph_texture_desc impossible = colour_desc("impossible");
            impossible.width = 0;   // the null device refuses a zero-sized texture
            refused = builder.create_texture(impossible);
            builder.write(refused);
        });
        scripted_pass consumer("consumer", fixture.log, [&](pass_builder &builder) {
            builder.read(refused);
            builder.write(target);
        });
        scripted_pass fine("fine", fixture.log, [&](pass_builder &builder) {
            builder.write(target);
        });
        fixture.graph.add_pass(producer);
        fixture.graph.add_pass(consumer);
        fixture.graph.add_pass(fine);
        {
            expect_assert asserts = {};
            fixture.run();
            CHECK(asserts.count() == 0);
        }
        CHECK(fixture.log == std::vector<std::string>{"fine"});
        CHECK(fixture.stats.passesExecuted == 1);
        CHECK(fixture.stats.passesCulled == 2);
        CHECK_FALSE(fixture.graph.is_pass_live(0));
        CHECK_FALSE(fixture.graph.is_pass_live(1));
        CHECK(fixture.graph.is_pass_live(2));
        CHECK(fixture.graph.texture(refused) == nullptr);
        CHECK(logs.contains(core::log_level::ERR, "could not be allocated"));
        CHECK(logs.contains(core::log_level::ERR, "producer"));
    }

    TEST_CASE("render_graph - a pass without targets has no framebuffer and executes before compile is refused") {
        graph_fixture fixture = {};
        scripted_pass compute("compute", fixture.log, [&](pass_builder &builder) {
            builder.side_effect();
        }, [&](pass_context &context) {
            CHECK(context.framebuffer() == nullptr);
            ++context.stats().dispatches;
        });
        fixture.graph.add_pass(compute);
        fixture.run();
        CHECK(fixture.stats.dispatches == 1);
        CHECK(fixture.log == std::vector<std::string>{"compute"});
        // An empty graph compiles and executes to nothing.
        fixture.graph.reset();
        fixture.log.clear();
        fixture.run(2);
        CHECK(fixture.log.empty());
        CHECK(fixture.stats.passesExecuted == 0);
    }

    TEST_CASE(
      "regression - sweep-2026-11-12 F402 pass names of MAX_VIEWS graphs of MAX_PASSES_PER_VIEW passes are all recorded"
    ) {
        // One render_stats collects every view's graph of a frame; at the largest frame the list used to
        // stop at 192 names, so executed() and count() under-reported the last views.
        graph_fixture fixture = {};
        const auto sideEffect = [](pass_builder &builder) {
            builder.side_effect();
        };
        std::vector<std::unique_ptr<scripted_pass>> passes = {};
        for (u32 index = 0; index < MAX_PASSES_PER_VIEW; ++index) {
            const std::string name = "pass_" + std::to_string(index);
            passes.push_back(std::make_unique<scripted_pass>(name, fixture.log, sideEffect));
            passes.back()->mute();
        }
        fixture.stats.reset();
        for (u32 view = 0; view < MAX_VIEWS; ++view) {
            fixture.graph.reset();
            for (const std::unique_ptr<scripted_pass> &pass : passes) {
                fixture.graph.add_pass(*pass);
            }
            const u64 frameIndex = view + 1;
            fixture.graph.compile(*fixture.pool, frameIndex);
            fixture.commandList->open();
            fixture.graph.execute(
              *fixture.commandList,
              *fixture.framebuffers,
              fixture.constants,
              fixture.stats,
              nullptr
            );
            fixture.commandList->close();
            nvrhi::ICommandList *list = fixture.commandList.Get();
            fixture.device->native_device()->executeCommandLists(&list, 1);
            fixture.pool->end_frame(frameIndex);
        }
        CHECK(fixture.stats.passesExecuted == MAX_VIEWS * MAX_PASSES_PER_VIEW);
        CHECK(fixture.stats.passNames.size() == fixture.stats.passesExecuted);
        CHECK(fixture.stats.count(passes.front()->name()) == MAX_VIEWS);
        CHECK(fixture.stats.count(passes.back()->name()) == MAX_VIEWS);
        CHECK(std::string_view(fixture.stats.passNames.back()) == passes.back()->name());
    }

    TEST_CASE("regression - sweep-2026-11-12 F171 the renderer fixtures' null device logs command-list misuse") {
        // The null command list only counts what it records: drawing on a list that is not open or
        // without a graphics state succeeds on it. The renderer fixtures therefore run the null device
        // under NVRHI's validation layer, which logs the misuse as an ERROR (failing every case that
        // holds a log_capture); only the allocation gates keep the raw device.
        const auto misuse = [](rhi::device &device) {
            nvrhi::CommandListHandle commandList = device.native_device()->createCommandList();
            REQUIRE(commandList != nullptr);
            commandList->draw(nvrhi::DrawArguments());
            commandList->open();
            commandList->draw(nvrhi::DrawArguments());
            commandList->close();
        };
        {
            log_capture logs = {};
            logs.allow_errors();
            std::unique_ptr<rhi::device> device = renderer_support::make_device();
            CHECK(device->desc().enableDebugLayer);
            misuse(*device);
            CHECK(logs.contains(core::log_level::ERR, "must be opened"));
            CHECK(logs.contains(core::log_level::ERR, "Graphics state is not set"));
            CHECK(logs.count(core::log_level::ERR) == 2);
        }
        renderer_support::headless_renderer fixture = renderer_support::make_headless_renderer();
        CHECK(fixture.device->desc().enableDebugLayer);

        log_capture quiet = {};
        std::unique_ptr<rhi::device> raw = renderer_support::make_raw_device();
        CHECK_FALSE(raw->desc().enableDebugLayer);
        misuse(*raw);
        CHECK(quiet.count(core::log_level::ERR) == 0);
        renderer_support::headless_renderer gate = renderer_support::make_raw_headless_renderer();
        CHECK_FALSE(gate.device->desc().enableDebugLayer);
    }
}
