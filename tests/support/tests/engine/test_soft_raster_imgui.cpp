#include "conjure/testing/doctest.h"

#include "conjure/testing/raster_draw_list.h"
#include "conjure/testing/soft_raster.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/image.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <limits>
#include <vector>

// soft_raster.h's ImGui entry (docs/design/04b_editor_widget_kit.md 3.16.10; docs/design/19_ui_system.md 13.5), the
// adapter over the core that the kit's goldens use, built where ImGui is. It is fed real ImGui frames (coverage by the
// top-left rule, blending, clipping, gradients, the font atlas, unknown textures and callbacks, determinism, the PNG
// it writes, and the same bytes as the core given the same triangles) and draw data built by hand, which pins the
// scissor, DisplayPos and FramebufferScale, bilinear sampling, the fixed-point range and the bytes themselves with
// exact values: the hash pinned here is the one the rasteriser gave before its core was split from ImGui. The core's
// own cases, which need no ImGui, are in test_soft_raster.cpp.

using namespace conjure;
using namespace conjure::testing;

namespace {
    constexpr u64 ATLAS_ID = 1;

    /// <summary>
    /// An ImGui context of its own with a built default font atlas whose texture id is ATLAS_ID.
    /// </summary>
    class raster_context {
        private:
            ImGuiContext *mPrevious = nullptr;
            ImGuiContext *mContext = nullptr;
            unsigned char *mAtlas = nullptr;
            int mAtlasWidth = 0;
            int mAtlasHeight = 0;

        public:
            raster_context() :
                mPrevious(ImGui::GetCurrentContext()),
                mContext(ImGui::CreateContext()) {
                ImGui::SetCurrentContext(mContext);
                ImGuiIO &io = ImGui::GetIO();
                io.IniFilename = nullptr;
                io.LogFilename = nullptr;
                io.DisplaySize = ImVec2(64.0f, 48.0f);
                io.DeltaTime = 1.0f / 60.0f;
                io.Fonts->AddFontDefault();
                io.Fonts->GetTexDataAsRGBA32(&mAtlas, &mAtlasWidth, &mAtlasHeight);
                io.Fonts->SetTexID(static_cast<ImTextureID>(ATLAS_ID));
            }

            ~raster_context() {
                ImGui::DestroyContext(mContext);
                ImGui::SetCurrentContext(mPrevious);
            }

            raster_context(const raster_context &) = delete;
            raster_context &operator=(const raster_context &) = delete;
            raster_context(raster_context &&) = delete;
            raster_context &operator=(raster_context &&) = delete;

        public:
            /// <summary>
            /// One frame whose foreground draw list 'body' fills; returns the draw data.
            /// </summary>
            const ImDrawData &frame(const std::function<void(ImDrawList &)> &body) {
                ImGui::NewFrame();
                body(*ImGui::GetForegroundDrawList());
                ImGui::Render();
                return *ImGui::GetDrawData();
            }

            [[nodiscard]] raster_texture atlas() const noexcept {
                return raster_texture{ATLAS_ID, static_cast<u32>(mAtlasWidth), static_cast<u32>(mAtlasHeight), mAtlas};
            }
    };

    constexpr core::rgba8 BLACK = {0, 0, 0, 255};
    constexpr core::rgba8 RED = {255, 0, 0, 255};
    constexpr core::rgba8 GREEN = {0, 255, 0, 255};
    constexpr ImU32 RED_VERTEX = IM_COL32(255, 0, 0, 255);
    constexpr ImU32 GREEN_VERTEX = IM_COL32(0, 255, 0, 255);
    constexpr ImU32 WHITE_VERTEX = IM_COL32(255, 255, 255, 255);

    // Hand-made textures: one white texel, two texels side by side (black, white) and two stacked (black over white).
    constexpr u64 WHITE_ID = 7;
    constexpr u64 ACROSS_ID = 8;
    constexpr u64 DOWN_ID = 9;
    constexpr std::array<u8, 4> WHITE_TEXEL = {255, 255, 255, 255};
    constexpr std::array<u8, 8> BLACK_THEN_WHITE = {0, 0, 0, 255, 255, 255, 255, 255};

    // A 64 x 48 target at the origin, one unit per pixel, and the clip rectangle that covers it.
    constexpr ImVec4 WHOLE_TARGET = ImVec4(0.0f, 0.0f, 64.0f, 48.0f);

    /// <summary>
    /// Draw data built by hand: one draw list holding exactly the commands, vertices and indices added, so ImGui's own
    /// geometry stays out of the arithmetic a case pins down.
    /// </summary>
    class hand_draw_data {
        private:
            ImDrawList mList;
            ImDrawData mData = {};

        public:
            hand_draw_data(const ImVec2 &displayPos, const ImVec2 &displaySize, const ImVec2 &framebufferScale) :
                mList(nullptr) {
                mData.Valid = true;
                mData.DisplayPos = displayPos;
                mData.DisplaySize = displaySize;
                mData.FramebufferScale = framebufferScale;
                mData.CmdLists.push_back(&mList);
                mData.CmdListsCount = 1;
            }

            ~hand_draw_data() = default;

            // The draw data points at the list it holds.
            hand_draw_data(const hand_draw_data &) = delete;
            hand_draw_data &operator=(const hand_draw_data &) = delete;
            hand_draw_data(hand_draw_data &&) = delete;
            hand_draw_data &operator=(hand_draw_data &&) = delete;

        public:
            /// <summary>
            /// One command with the clip rectangle and texture, drawing the corners three by three as triangles.
            /// </summary>
            void add_triangles(const ImVec4 &clipRect, u64 textureId, std::initializer_list<ImDrawVert> corners) {
                ImDrawCmd command = {};
                command.ClipRect = clipRect;
                command.TextureId = static_cast<ImTextureID>(textureId);
                command.IdxOffset = static_cast<unsigned int>(mList.IdxBuffer.Size);
                command.ElemCount = static_cast<unsigned int>(corners.size());
                for (const ImDrawVert &corner : corners) {
                    mList.IdxBuffer.push_back(static_cast<ImDrawIdx>(mList.VtxBuffer.Size));
                    mList.VtxBuffer.push_back(corner);
                }
                mList.CmdBuffer.push_back(command);
                mData.TotalVtxCount = mList.VtxBuffer.Size;
                mData.TotalIdxCount = mList.IdxBuffer.Size;
            }

            /// <summary>
            /// One command drawing the rectangle as ImGui's PrimRectUV does: two triangles over its four corners.
            /// </summary>
            void add_rect(
              const ImVec4 &clipRect,
              u64 textureId,
              const ImVec2 &min,
              const ImVec2 &max,
              const ImVec2 &uvMin,
              const ImVec2 &uvMax,
              ImU32 colour
            ) {
                const ImDrawVert topLeft = {min, uvMin, colour};
                const ImDrawVert topRight = {ImVec2(max.x, min.y), ImVec2(uvMax.x, uvMin.y), colour};
                const ImDrawVert bottomRight = {max, uvMax, colour};
                const ImDrawVert bottomLeft = {ImVec2(min.x, max.y), ImVec2(uvMin.x, uvMax.y), colour};
                add_triangles(clipRect, textureId, {topLeft, topRight, bottomRight, topLeft, bottomRight, bottomLeft});
            }

            /// <summary>
            /// A rectangle filled with one colour through the white texture (WHITE_ID).
            /// </summary>
            void add_fill(const ImVec4 &clipRect, const ImVec2 &min, const ImVec2 &max, ImU32 colour) {
                add_rect(clipRect, WHITE_ID, min, max, ImVec2(0.5f, 0.5f), ImVec2(0.5f, 0.5f), colour);
            }

            [[nodiscard]] const ImDrawData &data() const noexcept {
                return mData;
            }
    };

    /// <summary>
    /// A cleared 64 x 48 target that knows the hand-made textures.
    /// </summary>
    soft_raster hand_target() {
        soft_raster raster(64, 48);
        raster.add_texture(raster_texture{WHITE_ID, 1, 1, WHITE_TEXEL.data()});
        raster.add_texture(raster_texture{ACROSS_ID, 2, 1, BLACK_THEN_WHITE.data()});
        raster.add_texture(raster_texture{DOWN_ID, 1, 2, BLACK_THEN_WHITE.data()});
        raster.clear(BLACK);
        return raster;
    }

    /// <summary>
    /// A grey of the level with full alpha, as a black-and-white texture samples to under white vertices.
    /// </summary>
    core::rgba8 grey(u8 level) {
        return core::rgba8{level, level, level, 255};
    }
}

TEST_SUITE("testing/soft_raster") {
    TEST_CASE("soft_raster - a cleared target, its pixels, hash and image") {
        soft_raster raster(4, 3);
        CHECK(raster.width() == 4);
        CHECK(raster.height() == 3);
        CHECK(raster.pixels().size() == 4 * 3 * 4);
        CHECK(raster.pixel(0, 0) == core::rgba8{0, 0, 0, 0});
        const u64 empty = raster.pixel_hash();
        raster.clear(RED);
        CHECK(raster.pixel(3, 2) == RED);
        CHECK(raster.pixel(4, 0) == core::rgba8{0, 0, 0, 0});
        CHECK(raster.pixel_hash() != empty);
        const core::image image = raster.to_image();
        CHECK(image.width() == 4);
        CHECK(image.pixel(2, 1) == RED);
        const soft_raster nothing(0, 0);
        CHECK(nothing.to_image().is_empty());
        soft_raster moved = std::move(raster);
        CHECK(moved.pixel(1, 1) == RED);
    }

    TEST_CASE("soft_raster - a rectangle covers exactly the pixels whose centres it holds") {
        raster_context context;
        const ImDrawData &data = context.frame([](ImDrawList &drawList) {
            drawList.AddRectFilled(ImVec2(10.0f, 10.0f), ImVec2(20.0f, 15.0f), IM_COL32(255, 0, 0, 255));
        });
        soft_raster raster(64, 48);
        raster.add_texture(context.atlas());
        raster.clear(BLACK);
        const raster_stats stats = raster.draw(data);
        CHECK(stats.triangles == 2);
        CHECK(stats.flatTriangles == 2);
        CHECK(stats.pixelsShaded == 50);
        CHECK(stats.unknownTextures == 0);
        CHECK(raster.pixel(10, 10) == RED);
        CHECK(raster.pixel(19, 14) == RED);
        CHECK(raster.pixel(20, 14) == BLACK);
        CHECK(raster.pixel(19, 15) == BLACK);
        CHECK(raster.pixel(9, 10) == BLACK);
    }

    TEST_CASE("soft_raster - translucent shapes blend once, even along the edges two triangles share") {
        raster_context context;
        const ImDrawData &data = context.frame([](ImDrawList &drawList) {
            drawList.AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(20.0f, 20.0f), IM_COL32(255, 255, 255, 128));
            drawList.AddRectFilled(ImVec2(20.0f, 0.0f), ImVec2(40.0f, 20.0f), IM_COL32(255, 255, 255, 128));
        });
        soft_raster raster(64, 48);
        raster.add_texture(context.atlas());
        raster.clear(BLACK);
        (void) raster.draw(data);
        const core::rgba8 once = raster.pixel(5, 15);
        CHECK(once.r == 128);
        CHECK(raster.pixel(10, 10) == once);      // on the diagonal the two triangles share
        CHECK(raster.pixel(19, 3) == once);
        CHECK(raster.pixel(20, 3) == once);       // the edge the two rectangles share
        CHECK(raster.pixel(39, 19) == once);
    }

    TEST_CASE("soft_raster - clip rectangles cut, gradients interpolate, glyphs sample the atlas") {
        raster_context context;
        const ImDrawData &data = context.frame([](ImDrawList &drawList) {
            drawList.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(15.0f, 48.0f));
            drawList.AddRectFilled(ImVec2(10.0f, 0.0f), ImVec2(30.0f, 4.0f), IM_COL32(255, 0, 0, 255));
            drawList.PopClipRect();
            const ImU32 black = IM_COL32(0, 0, 0, 255);
            const ImU32 white = IM_COL32(255, 255, 255, 255);
            drawList.AddRectFilledMultiColor(ImVec2(0.0f, 10.0f), ImVec2(64.0f, 14.0f), black, white, white, black);
            drawList.AddText(ImVec2(2.0f, 20.0f), IM_COL32(0, 255, 0, 255), "Kit");
        });
        soft_raster raster(64, 48);
        raster.add_texture(context.atlas());
        raster.clear(BLACK);
        (void) raster.draw(data);
        CHECK(raster.pixel(14, 1) == RED);
        CHECK(raster.pixel(15, 1) == BLACK);
        CHECK(raster.pixel(5, 12).r < raster.pixel(30, 12).r);
        CHECK(raster.pixel(30, 12).r < raster.pixel(60, 12).r);
        u32 green = 0;
        for (u32 y = 18; y < 36; ++y) {
            for (u32 x = 0; x < 40; ++x) {
                green += raster.pixel(x, y).g > 0 ? 1u : 0u;
            }
        }
        CHECK(green > 10);
    }

    TEST_CASE("soft_raster - an unknown texture draws white and callbacks are skipped") {
        raster_context context;
        const ImDrawData &data = context.frame([](ImDrawList &drawList) {
            drawList.AddImage(static_cast<ImTextureID>(42), ImVec2(0.0f, 0.0f), ImVec2(8.0f, 8.0f));
            drawList.AddCallback([](const ImDrawList *, const ImDrawCmd *) {}, nullptr);
        });
        soft_raster raster(64, 48);
        raster.add_texture(context.atlas());
        raster.clear(BLACK);
        const raster_stats stats = raster.draw(data);
        CHECK(stats.unknownTextures == 1);
        CHECK(stats.callbacksSkipped == 1);
        // The image's tint (opaque white) over the missing texture's white texel.
        CHECK(raster.pixel(4, 4) == core::rgba8{255, 255, 255, 255});
        // A later registration of the same id replaces the texture.
        const u8 blue[4] = {0, 0, 255, 255};
        raster.add_texture(raster_texture{42, 1, 1, blue});
        raster.add_texture(raster_texture{42, 1, 1, blue});
        (void) raster.draw(data);
        CHECK(raster.pixel(4, 4) == core::rgba8{0, 0, 255, 255});
    }

    TEST_CASE("soft_raster - the same frame gives the same bytes, and the PNG reads back equal") {
        const auto render = []() {
            raster_context context;
            const ImDrawData &data = context.frame([](ImDrawList &drawList) {
                drawList.AddCircleFilled(ImVec2(30.0f, 20.0f), 12.5f, IM_COL32(200, 120, 40, 230));
                drawList.AddLine(ImVec2(0.0f, 0.0f), ImVec2(63.0f, 47.0f), IM_COL32(255, 255, 255, 255), 1.5f);
                drawList.AddText(ImVec2(4.0f, 30.0f), IM_COL32(255, 255, 255, 255), "0.5");
            });
            soft_raster raster(64, 48);
            raster.add_texture(context.atlas());
            raster.clear(core::rgba8{29, 32, 38, 255});
            (void) raster.draw(data);
            return raster;
        };
        const soft_raster first = render();
        const soft_raster second = render();
        CHECK(first.pixel_hash() == second.pixel_hash());
        CHECK(first.pixels() == second.pixels());

        temp_directory scratch;
        const std::filesystem::path file = scratch.path() / "frame.png";
        CONJURE_REQUIRE_OK(first.write_png(file));
        const core::result<core::image> loaded = core::image::load_file(file);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value() == first.to_image());
    }

    TEST_CASE("soft_raster - the ImGui entry gives the bytes the core gives for the same triangles") {
        raster_context context;
        const ImDrawData &data = context.frame([](ImDrawList &drawList) {
            drawList.PushClipRect(ImVec2(3.5f, 2.25f), ImVec2(50.75f, 40.5f));
            drawList.AddCircleFilled(ImVec2(30.0f, 20.0f), 12.5f, IM_COL32(200, 120, 40, 230));
            drawList.AddRectFilledMultiColor(
              ImVec2(0.0f, 30.0f),
              ImVec2(64.0f, 36.0f),
              IM_COL32(0, 0, 0, 255),
              IM_COL32(255, 255, 255, 128),
              IM_COL32(255, 255, 255, 255),
              IM_COL32(0, 0, 0, 64)
            );
            drawList.PopClipRect();
            drawList.AddLine(ImVec2(0.0f, 0.0f), ImVec2(63.0f, 47.0f), IM_COL32(255, 255, 255, 255), 1.5f);
            drawList.AddText(ImVec2(4.0f, 30.0f), IM_COL32(40, 255, 90, 255), "Kit 0.5");
        });
        REQUIRE(data.DisplayPos.x == 0.0f);
        REQUIRE(data.DisplayPos.y == 0.0f);
        REQUIRE(data.FramebufferScale.x == 1.0f);
        REQUIRE(data.FramebufferScale.y == 1.0f);

        // At the origin and scale 1, ImGui's vertices and clip rectangles are already target pixels: the core's list
        // is the draw data copied field by field.
        raster_draw_list list = {};
        for (i32 listIndex = 0; listIndex < data.CmdListsCount; ++listIndex) {
            const ImDrawList &source = *data.CmdLists[listIndex];
            const u32 vertexBase = static_cast<u32>(list.vertices.size());
            const u32 indexBase = static_cast<u32>(list.indices.size());
            for (const ImDrawVert &vertex : source.VtxBuffer) {
                const ImU32 colour = vertex.col;
                list.vertices.push_back(raster_vertex{
                  vertex.pos.x,
                  vertex.pos.y,
                  vertex.uv.x,
                  vertex.uv.y,
                  pack_raster_colour(
                    static_cast<u8>((colour >> IM_COL32_R_SHIFT) & 0xFFu),
                    static_cast<u8>((colour >> IM_COL32_G_SHIFT) & 0xFFu),
                    static_cast<u8>((colour >> IM_COL32_B_SHIFT) & 0xFFu),
                    static_cast<u8>((colour >> IM_COL32_A_SHIFT) & 0xFFu)
                  )
                });
            }
            for (const ImDrawIdx index : source.IdxBuffer) {
                list.indices.push_back(index);
            }
            for (const ImDrawCmd &command : source.CmdBuffer) {
                REQUIRE(command.UserCallback == nullptr);
                list.commands.push_back(raster_command{
                  .clip = {command.ClipRect.x, command.ClipRect.y, command.ClipRect.z, command.ClipRect.w},
                  .texture = static_cast<u64>(command.GetTexID()),
                  .vertexOffset = vertexBase + command.VtxOffset,
                  .firstIndex = indexBase + command.IdxOffset,
                  .indexCount = command.ElemCount,
                  .edgeGain = 0.0f,
                  .material = raster_material::TEXTURE
                });
            }
        }

        soft_raster throughImGui(64, 48);
        throughImGui.add_texture(context.atlas());
        throughImGui.clear(core::rgba8{29, 32, 38, 255});
        const raster_stats imguiStats = throughImGui.draw(data);
        soft_raster throughCore(64, 48);
        throughCore.add_texture(context.atlas());
        throughCore.clear(core::rgba8{29, 32, 38, 255});
        const raster_stats coreStats = throughCore.draw(list);

        CHECK(imguiStats.triangles > 20);
        CHECK(imguiStats.triangles == coreStats.triangles);
        CHECK(imguiStats.pixelsShaded == coreStats.pixelsShaded);
        CHECK(imguiStats.commands == coreStats.commands);
        CHECK(imguiStats.rejectedCommands == 0);
        CHECK(throughImGui.pixels() == throughCore.pixels());
    }

    TEST_CASE("regression - build-tooling-1 a fractional clip edge keeps the pixel the renderer's scissor keeps") {
        // imgui_renderer.cpp truncates the scissor's minimum and rounds its maximum up, so a clip edge through a pixel
        // keeps that pixel on both sides.
        hand_draw_data hand(ImVec2(0.0f, 0.0f), ImVec2(64.0f, 48.0f), ImVec2(1.0f, 1.0f));
        hand.add_fill(ImVec4(0.0f, 0.0f, 14.5f, 48.0f), ImVec2(10.0f, 0.0f), ImVec2(30.0f, 4.0f), RED_VERTEX);
        hand.add_fill(ImVec4(10.75f, 0.0f, 64.0f, 48.0f), ImVec2(5.0f, 6.0f), ImVec2(20.0f, 8.0f), RED_VERTEX);
        hand.add_fill(ImVec4(40.0f, 10.5f, 64.0f, 13.25f), ImVec2(40.0f, 5.0f), ImVec2(44.0f, 20.0f), RED_VERTEX);
        // A clip rectangle narrower than a pixel, inside one column, still draws that column.
        hand.add_fill(ImVec4(30.2f, 20.0f, 30.6f, 48.0f), ImVec2(25.0f, 20.0f), ImVec2(40.0f, 22.0f), RED_VERTEX);
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.data());

        // Right edge at 14.5: columns 10 to 14.
        CHECK(raster.pixel(9, 1) == BLACK);
        CHECK(raster.pixel(10, 1) == RED);
        CHECK(raster.pixel(14, 1) == RED);
        CHECK(raster.pixel(15, 1) == BLACK);

        // Left edge at 10.75: columns 10 to 19.
        CHECK(raster.pixel(9, 6) == BLACK);
        CHECK(raster.pixel(10, 6) == RED);
        CHECK(raster.pixel(19, 7) == RED);
        CHECK(raster.pixel(20, 7) == BLACK);

        // Top edge at 10.5 and bottom edge at 13.25: rows 10 to 13.
        CHECK(raster.pixel(40, 9) == BLACK);
        CHECK(raster.pixel(40, 10) == RED);
        CHECK(raster.pixel(43, 13) == RED);
        CHECK(raster.pixel(43, 14) == BLACK);

        // 30.2 to 30.6: column 30 alone.
        CHECK(raster.pixel(29, 20) == BLACK);
        CHECK(raster.pixel(30, 20) == RED);
        CHECK(raster.pixel(30, 21) == RED);
        CHECK(raster.pixel(31, 20) == BLACK);

        CHECK(stats.pixelsShaded == 5 * 4 + 10 * 2 + 4 * 4 + 1 * 2);
    }

    TEST_CASE("soft_raster - DisplayPos and FramebufferScale map positions and clip rectangles to target pixels") {
        // A viewport at (100, 50) drawn at twice its size: a point p lands on (p - (100, 50)) * 2.
        hand_draw_data hand(ImVec2(100.0f, 50.0f), ImVec2(32.0f, 24.0f), ImVec2(2.0f, 2.0f));
        // (105, 55) to (110, 58) is (10, 10) to (20, 16); the clip's right edge, (107.25 - 100) * 2 = 14.5, keeps
        // column 14.
        hand.add_fill(ImVec4(100.0f, 50.0f, 107.25f, 70.0f), ImVec2(105.0f, 55.0f), ImVec2(110.0f, 58.0f), RED_VERTEX);
        // (118, 59) to (125, 64) is (36, 18) to (50, 28); the clip's corner (120.25, 60.75) is (40.5, 21.5), which
        // truncates to (40, 21), and its far corner lies beyond the target.
        hand.add_fill(
          ImVec4(120.25f, 60.75f, 200.0f, 200.0f),
          ImVec2(118.0f, 59.0f),
          ImVec2(125.0f, 64.0f),
          GREEN_VERTEX
        );
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.data());

        CHECK(raster.pixel(10, 10) == RED);
        CHECK(raster.pixel(14, 15) == RED);
        CHECK(raster.pixel(9, 10) == BLACK);
        CHECK(raster.pixel(10, 9) == BLACK);
        CHECK(raster.pixel(15, 10) == BLACK);
        CHECK(raster.pixel(10, 16) == BLACK);

        CHECK(raster.pixel(40, 21) == GREEN);
        CHECK(raster.pixel(49, 27) == GREEN);
        CHECK(raster.pixel(39, 21) == BLACK);
        CHECK(raster.pixel(40, 20) == BLACK);
        CHECK(raster.pixel(50, 27) == BLACK);
        CHECK(raster.pixel(49, 28) == BLACK);

        CHECK(stats.pixelsShaded == 5 * 6 + 10 * 7);
    }

    TEST_CASE("soft_raster - bilinear sampling reads texel centres, blends between them and clamps at the edges") {
        hand_draw_data hand(ImVec2(0.0f, 0.0f), ImVec2(64.0f, 48.0f), ImVec2(1.0f, 1.0f));
        // Row 0: four pixels across the two texels. Their centres sit at an eighth, three eighths, five eighths and
        // seven eighths of it, a quarter texel left and right of each texel's centre.
        hand.add_rect(
          WHOLE_TARGET,
          ACROSS_ID,
          ImVec2(0.0f, 0.0f),
          ImVec2(4.0f, 1.0f),
          ImVec2(0.0f, 0.0f),
          ImVec2(1.0f, 1.0f),
          WHITE_VERTEX
        );
        // Rows 2 and 4: one pixel per texture coordinate, across and down: the first texel's centre, the midpoint,
        // the second texel's centre, and a coordinate beyond either edge.
        const std::array<f32, 5> coordinates = {0.25f, 0.5f, 0.75f, -1.0f, 2.0f};
        for (usize index = 0; index < coordinates.size(); ++index) {
            const f32 left = static_cast<f32>(index);
            const ImVec2 across = ImVec2(coordinates[index], 0.5f);
            const ImVec2 down = ImVec2(0.5f, coordinates[index]);
            const ImVec2 acrossMax = ImVec2(left + 1.0f, 3.0f);
            const ImVec2 downMax = ImVec2(left + 1.0f, 5.0f);
            hand.add_rect(WHOLE_TARGET, ACROSS_ID, ImVec2(left, 2.0f), acrossMax, across, across, WHITE_VERTEX);
            hand.add_rect(WHOLE_TARGET, DOWN_ID, ImVec2(left, 4.0f), downMax, down, down, WHITE_VERTEX);
        }
        soft_raster raster = hand_target();
        (void) raster.draw(hand.data());

        // Interpolated coordinates: the first pixel clamps to the black texel, the last to the white one, and the two
        // between take a quarter and three quarters of white (63.75 and 191.25 with 8-bit weights: 64 and 191).
        CHECK(raster.pixel(0, 0) == grey(0));
        CHECK(raster.pixel(1, 0) == grey(64));
        CHECK(raster.pixel(2, 0) == grey(191));
        CHECK(raster.pixel(3, 0) == grey(255));

        const std::array<u8, 5> expected = {0, 128, 255, 0, 255};
        for (usize index = 0; index < expected.size(); ++index) {
            CAPTURE(index);
            CHECK(raster.pixel(static_cast<u32>(index), 2) == grey(expected[index]));
            CHECK(raster.pixel(static_cast<u32>(index), 4) == grey(expected[index]));
        }
    }

    TEST_CASE("soft_raster - hand-built draw data gives pinned bytes on every compiler and platform") {
        // Fractional positions, texture coordinates and clip edges, a viewport offset and scale, a colour gradient,
        // translucency and a 4 x 4 texture of distinct texels. Nothing of ImGui's own geometry is involved, so a
        // change of these bytes is a change of the rasteriser.
        std::array<u8, 4 * 4 * 4> texels = {};
        for (u32 index = 0; index < 16; ++index) {
            texels[index * 4 + 0] = static_cast<u8>(index * 16);
            texels[index * 4 + 1] = static_cast<u8>(255 - index * 13);
            texels[index * 4 + 2] = static_cast<u8>((index * 71) % 256);
            texels[index * 4 + 3] = static_cast<u8>(128 + index * 8);
        }
        constexpr u64 TEXELS_ID = 10;

        hand_draw_data hand(ImVec2(-3.5f, 2.25f), ImVec2(42.0f, 32.0f), ImVec2(1.5f, 1.5f));
        hand.add_triangles(ImVec4(-3.5f, 2.25f, 35.3f, 30.1f), TEXELS_ID, {
          ImDrawVert{ImVec2(-1.3f, 4.7f), ImVec2(0.1f, 0.2f), IM_COL32(255, 40, 40, 200)},
          ImDrawVert{ImVec2(34.6f, 9.9f), ImVec2(0.9f, 0.35f), IM_COL32(40, 255, 40, 160)},
          ImDrawVert{ImVec2(8.1f, 32.3f), ImVec2(0.4f, 1.3f), IM_COL32(40, 40, 255, 255)}
        });
        hand.add_fill(
          ImVec4(1.7f, 3.3f, 20.45f, 18.85f),
          ImVec2(0.25f, 5.5f),
          ImVec2(27.75f, 12.125f),
          IM_COL32(250, 220, 10, 96)
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{TEXELS_ID, 4, 4, texels.data()});
        raster.clear(core::rgba8{29, 32, 38, 255});
        const raster_stats stats = raster.draw(hand.data());

        CHECK(stats.triangles == 3);
        CHECK(stats.flatTriangles == 2);
        CHECK(stats.pixelsShaded == 1345);
        CHECK(raster.pixel_hash() == 0xFF934444B39A5F89ull);
    }

    TEST_CASE("regression - build-tooling-9 an image zoomed to thousands of pixels samples the right texels") {
        // A 4096-texel strip drawn 12000 pixels wide, so that only its last 22 texels reach the 64 x 48 target. There
        // a pixel's weight times its texture coordinate passes 64 bits, which the exact interpolation overflowed.
        constexpr u32 STRIP_WIDTH = 4096;
        constexpr u64 STRIP_ID = 11;
        // The strip is black up to texel 4070, then brightens by 10 per texel.
        const auto level = [](f64 texel) {
            const f64 index = std::clamp(texel, 0.0, static_cast<f64>(STRIP_WIDTH - 1));
            return std::clamp((index - 4070.0) * 10.0, 0.0, 255.0);
        };
        std::vector<u8> strip(static_cast<usize>(STRIP_WIDTH) * 4, 255);
        for (u32 texel = 0; texel < STRIP_WIDTH; ++texel) {
            const u8 value = static_cast<u8>(level(static_cast<f64>(texel)));
            strip[texel * 4 + 0] = value;
            strip[texel * 4 + 1] = value;
            strip[texel * 4 + 2] = value;
        }

        hand_draw_data hand(ImVec2(0.0f, 0.0f), ImVec2(64.0f, 48.0f), ImVec2(1.0f, 1.0f));
        hand.add_rect(
          WHOLE_TARGET,
          STRIP_ID,
          ImVec2(-11936.0f, -11952.0f),
          ImVec2(64.0f, 48.0f),
          ImVec2(0.0f, 0.0f),
          ImVec2(1.0f, 1.0f),
          WHITE_VERTEX
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{STRIP_ID, STRIP_WIDTH, 1, strip.data()});
        const raster_stats stats = raster.draw(hand.data());
        CHECK(stats.outOfRangeTriangles == 0);
        CHECK(stats.pixelsShaded == 64 * 48);

        // What bilinear sampling gives at a pixel centre, worked out in double precision: the 8-bit blend weights and
        // the rounding keep the rasteriser within one level of it.
        const auto expected = [&](u32 column) {
            const f64 texel = (static_cast<f64>(column) + 0.5 + 11936.0) / 12000.0 * STRIP_WIDTH - 0.5;
            const f64 left = std::floor(texel);
            const f64 fraction = texel - left;
            return level(left) * (1.0 - fraction) + level(left + 1.0) * fraction;
        };
        for (const u32 row : {0u, 23u, 47u}) {
            for (const u32 column : {0u, 20u, 41u, 63u}) {
                CAPTURE(row);
                CAPTURE(column);
                const f64 shown = static_cast<f64>(raster.pixel(column, row).r);
                CHECK(std::abs(shown - expected(column)) <= 1.0);
            }
        }
    }

    TEST_CASE("soft_raster - a triangle beyond the fixed-point range or with a value that is not finite is not drawn") {
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();
        const f32 infinity = std::numeric_limits<f32>::infinity();
        const ImVec2 centre = ImVec2(0.5f, 0.5f);
        const ImU32 ink = RED_VERTEX;
        hand_draw_data hand(ImVec2(0.0f, 0.0f), ImVec2(64.0f, 48.0f), ImVec2(1.0f, 1.0f));
        // Both triangles of a rectangle hold its top-left and bottom-right corners, so a bad corner there refuses
        // both: ten triangles refused below.
        hand.add_fill(WHOLE_TARGET, ImVec2(notANumber, 0.0f), ImVec2(8.0f, 8.0f), RED_VERTEX);
        hand.add_fill(WHOLE_TARGET, ImVec2(0.0f, 10.0f), ImVec2(3.0e6f, 18.0f), RED_VERTEX);
        // 2^21 pixels is the first position out of range.
        hand.add_fill(WHOLE_TARGET, ImVec2(0.0f, 20.0f), ImVec2(2097152.0f, 24.0f), RED_VERTEX);
        const ImVec2 infinite = ImVec2(infinity, 0.5f);
        hand.add_rect(WHOLE_TARGET, WHITE_ID, ImVec2(0.0f, 26.0f), ImVec2(8.0f, 30.0f), centre, infinite, ink);
        // 3e6 texels of the one-texel white texture.
        const ImVec2 farCoordinate = ImVec2(3.0e6f, 0.5f);
        hand.add_rect(WHOLE_TARGET, WHITE_ID, ImVec2(0.0f, 32.0f), ImVec2(8.0f, 36.0f), centre, farCoordinate, ink);
        // A clip rectangle that is not a number draws nothing and refuses nothing.
        hand.add_fill(ImVec4(notANumber, 0.0f, 64.0f, 48.0f), ImVec2(0.0f, 38.0f), ImVec2(8.0f, 40.0f), RED_VERTEX);
        // One pixel short of 2^21 is still drawn.
        hand.add_fill(WHOLE_TARGET, ImVec2(40.0f, 42.0f), ImVec2(2097151.0f, 46.0f), GREEN_VERTEX);
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.data());

        CHECK(stats.outOfRangeTriangles == 10);
        CHECK(stats.triangles == 2);
        CHECK(stats.pixelsShaded == 24 * 4);
        for (const u32 row : {4u, 14u, 22u, 28u, 34u, 39u}) {
            CAPTURE(row);
            CHECK(raster.pixel(4, row) == BLACK);
        }
        CHECK(raster.pixel(40, 42) == GREEN);
        CHECK(raster.pixel(63, 45) == GREEN);
    }

    TEST_CASE("regression - build-tooling-5 a moved-from raster is an empty target that draws nothing") {
        hand_draw_data hand(ImVec2(0.0f, 0.0f), ImVec2(64.0f, 48.0f), ImVec2(1.0f, 1.0f));
        hand.add_fill(WHOLE_TARGET, ImVec2(0.0f, 0.0f), ImVec2(4.0f, 3.0f), GREEN_VERTEX);

        soft_raster source(4, 3);
        source.add_texture(raster_texture{WHITE_ID, 1, 1, WHITE_TEXEL.data()});
        source.clear(RED);
        soft_raster moved(std::move(source));
        CHECK(moved.width() == 4);
        CHECK(moved.height() == 3);
        CHECK(moved.pixel(3, 2) == RED);

        // The moved-from object is read on purpose: its size must have gone with its pixels, or pixel() and draw()
        // would index an empty buffer.
        REQUIRE(source.width() == 0);
        REQUIRE(source.height() == 0);
        CHECK(source.pixels().empty());
        CHECK(source.pixel(0, 0) == core::rgba8{0, 0, 0, 0});
        CHECK(source.to_image().is_empty());
        const raster_stats emptyStats = source.draw(hand.data());
        CHECK(emptyStats.commands == 1);
        CHECK(emptyStats.pixelsShaded == 0);

        // Assignment hands over the textures as well: the target samples the white texel, the source keeps none.
        soft_raster target(2, 2);
        target = std::move(moved);
        CHECK(target.width() == 4);
        CHECK(target.height() == 3);
        REQUIRE(moved.width() == 0);
        REQUIRE(moved.height() == 0);
        CHECK(moved.pixels().empty());
        const raster_stats targetStats = target.draw(hand.data());
        CHECK(targetStats.unknownTextures == 0);
        CHECK(targetStats.pixelsShaded == 12);
        CHECK(target.pixel(3, 2) == GREEN);
        moved = soft_raster(1, 1);
        const raster_stats reusedStats = moved.draw(hand.data());
        CHECK(reusedStats.unknownTextures == 1);
    }
}
