#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "renderer_test_support.h"

#include "renderer/gpu_types.h"

#include "conjure/renderer/debug_draw.h"
#include "conjure/renderer/limits.h"
#include "conjure/renderer/sprite_batch.h"
#include "conjure/renderer/ui_draw_list.h"

#include "conjure/core/math.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"

#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <istream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The GPU type mirror (docs/design/02_renderer.md 2.5, 10 "test_gpu_types"): the #defines of
// engine/shaders/shared/gpu_types.hlsli are re-read from the source tree and compared with the C++
// constants and struct sizes, and the HLSL gpu_view_constants members are laid out and compared with
// the C++ offsets, so the two files cannot drift apart silently.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {

    /// <summary>
    /// Evaluates the integer expressions the HLSL header uses: decimal and hex literals, defined
    /// names, + - * / and parentheses.
    /// </summary>
    class define_evaluator {
        private:
            const std::map<std::string, std::string> &mDefines;
            std::string_view mText = {};
            usize mPosition = 0;

        public:
            explicit define_evaluator(const std::map<std::string, std::string> &defines) :
                mDefines(defines) {}

            [[nodiscard]] std::optional<i64> evaluate(std::string_view text) {
                mText = text;
                mPosition = 0;
                const std::optional<i64> value = sum();
                skip_spaces();
                if (!value.has_value() || mPosition != mText.size()) {
                    return std::nullopt;
                }
                return value;
            }

        private:
            [[nodiscard]] static bool is_alnum(char character) noexcept {
                return std::isalnum(static_cast<unsigned char>(character)) != 0;
            }

            void skip_spaces() {
                while (mPosition < mText.size() && std::isspace(static_cast<unsigned char>(mText[mPosition])) != 0) {
                    ++mPosition;
                }
            }

            [[nodiscard]] std::optional<i64> sum() {
                std::optional<i64> left = product();
                while (left.has_value()) {
                    skip_spaces();
                    if (mPosition >= mText.size() || (mText[mPosition] != '+' && mText[mPosition] != '-')) {
                        break;
                    }
                    const char op = mText[mPosition++];
                    const std::optional<i64> right = product();
                    if (!right.has_value()) {
                        return std::nullopt;
                    }
                    left = op == '+' ? *left + *right : *left - *right;
                }
                return left;
            }

            [[nodiscard]] std::optional<i64> product() {
                std::optional<i64> left = atom();
                while (left.has_value()) {
                    skip_spaces();
                    if (mPosition >= mText.size() || (mText[mPosition] != '*' && mText[mPosition] != '/')) {
                        break;
                    }
                    const char op = mText[mPosition++];
                    const std::optional<i64> right = atom();
                    if (!right.has_value() || (op == '/' && *right == 0)) {
                        return std::nullopt;
                    }
                    left = op == '*' ? *left * *right : *left / *right;
                }
                return left;
            }

            [[nodiscard]] std::optional<i64> atom() {
                skip_spaces();
                if (mPosition >= mText.size()) {
                    return std::nullopt;
                }
                const char first = mText[mPosition];
                if (first == '(') {
                    ++mPosition;
                    const std::optional<i64> inner = sum();
                    skip_spaces();
                    if (!inner.has_value() || mPosition >= mText.size() || mText[mPosition] != ')') {
                        return std::nullopt;
                    }
                    ++mPosition;
                    return inner;
                }
                if (std::isdigit(static_cast<unsigned char>(first)) != 0) {
                    const usize start = mPosition;
                    while (mPosition < mText.size() && is_alnum(mText[mPosition])) {
                        ++mPosition;
                    }
                    const std::string literal(mText.substr(start, mPosition - start));
                    const bool hex = literal.size() > 2 && literal[0] == '0'
                      && (literal[1] == 'x' || literal[1] == 'X');
                    return static_cast<i64>(std::stoull(literal, nullptr, hex ? 16 : 10));
                }
                if (std::isalpha(static_cast<unsigned char>(first)) != 0 || first == '_') {
                    const usize start = mPosition;
                    while (mPosition < mText.size() && (is_alnum(mText[mPosition]) || mText[mPosition] == '_')) {
                        ++mPosition;
                    }
                    const std::string name(mText.substr(start, mPosition - start));
                    const auto found = mDefines.find(name);
                    if (found == mDefines.end()) {
                        return std::nullopt;
                    }
                    define_evaluator nested(mDefines);
                    return nested.evaluate(found->second);
                }
                return std::nullopt;
            }
    };

    /// <summary>
    /// Reads every "#define NAME value" of the HLSL header.
    /// </summary>
    [[nodiscard]] std::map<std::string, std::string> read_defines(const std::filesystem::path &path) {
        std::map<std::string, std::string> defines = {};
        std::ifstream stream(path);
        REQUIRE_MESSAGE(stream.is_open(), path.string());
        std::string line = {};
        while (std::getline(stream, line)) {
            std::istringstream words(line);
            std::string hash = {};
            std::string name = {};
            words >> hash >> name;
            if (hash != "#define" || name.empty()) {
                continue;
            }
            std::string rest = {};
            std::getline(words, rest);
            const usize comment = rest.find("//");
            if (comment != std::string::npos) {
                rest.erase(comment);
            }
            defines[name] = std::string(core::str::trim(rest));
        }
        return defines;
    }

    /// <summary>
    /// One member of an HLSL struct: its name, its byte offset and size under constant-buffer packing,
    /// and the offset its trailing comment states ("// 896: ..."), when the comment starts with one.
    /// </summary>
    struct hlsl_member {
        std::string name = {};
        usize offset = 0;
        usize size = 0;
        std::optional<usize> commentOffset = std::nullopt;
    };

    /// <summary>
    /// The members of one HLSL struct in declaration order. valid is false when the struct was not
    /// found, was not closed, or declares a member read_hlsl_struct cannot size.
    /// </summary>
    struct hlsl_struct {
        bool valid = false;
        std::vector<hlsl_member> members = {};
        usize size = 0;
    };

    /// <summary>
    /// Byte size of the HLSL types the view constants use. Each is a multiple of 16 bytes, so under
    /// constant-buffer packing every member and every array element starts where the previous one ends;
    /// any other type returns 0 and makes the struct invalid.
    /// </summary>
    [[nodiscard]] usize hlsl_type_size(std::string_view type) noexcept {
        if (type == "float4x4") {
            return 64;
        }
        if (type == "float4" || type == "uint4" || type == "int4") {
            return 16;
        }
        return 0;
    }

    /// <summary>
    /// The offset a member comment starts with ("896: viewport ..." or "912 .. 1024"), if any.
    /// </summary>
    [[nodiscard]] std::optional<usize> comment_offset(std::string_view comment) {
        usize length = 0;
        while (length < comment.size() && std::isdigit(static_cast<unsigned char>(comment[length])) != 0) {
            ++length;
        }
        if (length == 0) {
            return std::nullopt;
        }
        return static_cast<usize>(std::stoull(std::string(comment.substr(0, length))));
    }

    /// <summary>
    /// Parses one member declaration, "type name;" or "type name[count];", into member; false when the
    /// line is not one or the type is unknown.
    /// </summary>
    [[nodiscard]] bool parse_member(std::string_view declaration, hlsl_member &member) {
        std::istringstream words{std::string(declaration)};
        std::string type = {};
        std::string name = {};
        std::string extra = {};
        words >> type >> name >> extra;
        if (type.empty() || name.size() < 2 || name.back() != ';' || !extra.empty()) {
            return false;
        }
        name.pop_back();
        usize count = 1;
        const usize bracket = name.find('[');
        if (bracket != std::string::npos) {
            const usize close = name.find(']', bracket);
            if (close != name.size() - 1) {
                return false;
            }
            const std::string digits = name.substr(bracket + 1, close - bracket - 1);
            if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) {
                return false;
            }
            count = static_cast<usize>(std::stoull(digits));
            name.erase(bracket);
        }
        const usize elementSize = hlsl_type_size(type);
        if (elementSize == 0 || count == 0 || name.empty()) {
            return false;
        }
        member.name = name;
        member.size = elementSize * count;
        return true;
    }

    /// <summary>
    /// Reads the members of "struct <name> {" up to its "};" from HLSL source text.
    /// </summary>
    [[nodiscard]] hlsl_struct read_hlsl_struct(std::istream &stream, std::string_view name) {
        hlsl_struct result = {};
        const std::string opening = "struct " + std::string(name) + " {";
        std::string line = {};
        bool inside = false;
        while (std::getline(stream, line)) {
            const usize commentStart = line.find("//");
            const std::string code(core::str::trim(std::string_view(line).substr(0, commentStart)));
            if (!inside) {
                inside = code == opening;
                continue;
            }
            if (code == "};") {
                result.valid = true;
                return result;
            }
            if (code.empty()) {
                continue;
            }
            hlsl_member member = {};
            if (!parse_member(code, member)) {
                return hlsl_struct();
            }
            if (commentStart != std::string::npos) {
                const std::string_view comment = std::string_view(line).substr(commentStart + 2);
                member.commentOffset = comment_offset(core::str::trim(comment));
            }
            member.offset = result.size;
            result.size += member.size;
            result.members.push_back(std::move(member));
        }
        return result;
    }

    [[nodiscard]] i64 value_of(const std::map<std::string, std::string> &defines, std::string_view name) {
        const auto found = defines.find(std::string(name));
        REQUIRE_MESSAGE(found != defines.end(), name);
        define_evaluator evaluator(defines);
        const std::optional<i64> value = evaluator.evaluate(found->second);
        REQUIRE_MESSAGE(value.has_value(), name);
        return *value;
    }
}

TEST_SUITE("renderer/gpu_types") {

    TEST_CASE("gpu_types - the HLSL header defines the same budgets, sizes and flags as the C++ side") {
        const std::filesystem::path path = renderer_support::shader_source_directory() / "shared" / "gpu_types.hlsli";
        REQUIRE(std::filesystem::exists(path));
        const std::map<std::string, std::string> defines = read_defines(path);
        CHECK(defines.contains("CONJURE_GPU_TYPES_HLSLI"));

        CHECK(value_of(defines, "CONJURE_MAX_VIEWS") == MAX_VIEWS);
        CHECK(value_of(defines, "CONJURE_MAX_LIGHTS_PER_VIEW") == MAX_LIGHTS_PER_VIEW);
        CHECK(value_of(defines, "CONJURE_MAX_LIGHTS_PER_TILE") == MAX_LIGHTS_PER_TILE);
        CHECK(value_of(defines, "CONJURE_LIGHT_TILE_SIZE") == LIGHT_TILE_SIZE);
        CHECK(value_of(defines, "CONJURE_MAX_SHADOW_CASCADES") == MAX_SHADOW_CASCADES);
        CHECK(value_of(defines, "CONJURE_MAX_SPRITES_PER_FRAME") == MAX_SPRITES_PER_FRAME);
        CHECK(value_of(defines, "CONJURE_MAX_DEBUG_VERTICES") == MAX_DEBUG_VERTICES);
        CHECK(value_of(defines, "CONJURE_MAX_MATERIAL_SLOTS") == MAX_MATERIAL_SLOTS);
        CHECK(value_of(defines, "CONJURE_INVALID_INDEX") == INVALID_INDEX);
        CHECK(value_of(defines, "CONJURE_EXPOSURE_HISTOGRAM_BINS") == EXPOSURE_HISTOGRAM_BINS);
        CHECK(value_of(defines, "CONJURE_BLOOM_MIP_COUNT") == BLOOM_MIP_COUNT);

        CHECK(value_of(defines, "CONJURE_GPU_VIEW_CONSTANTS_SIZE") == sizeof(gpu::view_constants));
        CHECK(value_of(defines, "CONJURE_GPU_INSTANCE_SIZE") == sizeof(gpu::instance));
        CHECK(value_of(defines, "CONJURE_GPU_LIGHT_SIZE") == sizeof(gpu::light));
        CHECK(value_of(defines, "CONJURE_GPU_SHADOW_TILE_SIZE") == sizeof(gpu::shadow_tile));
        CHECK(value_of(defines, "CONJURE_GPU_MATERIAL_CONSTANTS_SIZE") == sizeof(gpu::material_constants));
        CHECK(value_of(defines, "CONJURE_GPU_DRAW_CONSTANTS_SIZE") == sizeof(gpu::draw_constants));
        CHECK(value_of(defines, "CONJURE_GPU_SPRITE_VERTEX_SIZE") == sizeof(sprite_vertex));
        CHECK(value_of(defines, "CONJURE_GPU_DEBUG_VERTEX_SIZE") == sizeof(debug_vertex));
        CHECK(value_of(defines, "CONJURE_GPU_EXPOSURE_STATE_SIZE") == sizeof(gpu::exposure_state));
        CHECK(value_of(defines, "CONJURE_TILE_LIST_STRIDE") == gpu::TILE_LIST_STRIDE);
        CHECK(value_of(defines, "CONJURE_TILE_LIST_B_OFFSET") == gpu::TILE_LIST_B_OFFSET);

        CHECK(value_of(defines, "CONJURE_LIGHT_DIRECTIONAL") == static_cast<i64>(light_type::DIRECTIONAL));
        CHECK(value_of(defines, "CONJURE_LIGHT_POINT") == static_cast<i64>(light_type::POINT));
        CHECK(value_of(defines, "CONJURE_LIGHT_SPOT") == static_cast<i64>(light_type::SPOT));
        CHECK(value_of(defines, "CONJURE_SHADOW_FILTER_HARD") == static_cast<i64>(shadow_filter::HARD));
        CHECK(value_of(defines, "CONJURE_SHADOW_FILTER_PCF") == static_cast<i64>(shadow_filter::PCF));
        CHECK(value_of(defines, "CONJURE_SHADOW_FILTER_PCSS") == static_cast<i64>(shadow_filter::PCSS));
        CHECK(value_of(defines, "CONJURE_TONEMAP_ACES_FITTED") == static_cast<i64>(tonemap_operator::ACES_FITTED));
        CHECK(
          value_of(
            defines,
            "CONJURE_TONEMAP_REINHARD_EXTENDED"
          ) == static_cast<i64>(tonemap_operator::REINHARD_EXTENDED)
        );
        CHECK(value_of(defines, "CONJURE_TONEMAP_AGX") == static_cast<i64>(tonemap_operator::AGX));
        CHECK(value_of(defines, "CONJURE_TONEMAP_NONE") == static_cast<i64>(tonemap_operator::NONE));

        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_NO_POST_PROCESS") == gpu::VIEW_FLAG_NO_POST_PROCESS);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_SHADOWS") == gpu::VIEW_FLAG_SHADOWS);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_SSAO") == gpu::VIEW_FLAG_SSAO);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_ENVIRONMENT") == gpu::VIEW_FLAG_ENVIRONMENT);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_AUTO_EXPOSURE") == gpu::VIEW_FLAG_AUTO_EXPOSURE);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_BLOOM") == gpu::VIEW_FLAG_BLOOM);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_DEBUG_AO") == gpu::VIEW_FLAG_DEBUG_AO);
        CHECK(gpu::VIEW_FLAG_DEBUG_AO == 64);
        CHECK(value_of(defines, "CONJURE_VIEW_FLAG_KEEP_COVERAGE_ALPHA") == gpu::VIEW_FLAG_KEEP_COVERAGE_ALPHA);
        CHECK(value_of(defines, "CONJURE_MATERIAL_DOUBLE_SIDED") == gpu::MATERIAL_FLAG_DOUBLE_SIDED);
        CHECK(value_of(defines, "CONJURE_MATERIAL_UNLIT") == gpu::MATERIAL_FLAG_UNLIT);
        CHECK(value_of(defines, "CONJURE_MATERIAL_DIFFUSE_ONLY") == gpu::MATERIAL_FLAG_DIFFUSE_ONLY);
        CHECK(value_of(defines, "CONJURE_INSTANCE_RECEIVES_SHADOWS") == gpu::INSTANCE_FLAG_RECEIVES_SHADOWS);
        CHECK(value_of(defines, "CONJURE_INSTANCE_MIRRORED") == gpu::INSTANCE_FLAG_MIRRORED);
        CHECK(value_of(defines, "CONJURE_DRAW_FLAG_LIGHT_LIST_B") == gpu::DRAW_FLAG_LIGHT_LIST_B);
        CHECK(value_of(defines, "CONJURE_DRAW_FLAG_SCREEN_SPACE") == gpu::DRAW_FLAG_SCREEN_SPACE);
        CHECK(value_of(defines, "CONJURE_DRAW_FLAG_POINT_SAMPLER") == gpu::DRAW_FLAG_POINT_SAMPLER);
        CHECK(value_of(defines, "CONJURE_DRAW_FLAG_KARIS_AVERAGE") == gpu::DRAW_FLAG_KARIS_AVERAGE);
    }

    TEST_CASE("gpu_types - imgui.hlsl defines the push-constant size and flags the C++ side pushes") {
        // imgui.hlsl declares its own push-constant block (it cannot include gpu_types.hlsli, whose
        // draw_constants block sits at the same register), so its defines are compared here.
        const std::filesystem::path path = renderer_support::shader_source_directory() / "imgui.hlsl";
        REQUIRE(std::filesystem::exists(path));
        const std::map<std::string, std::string> defines = read_defines(path);
        CHECK(value_of(defines, "CONJURE_IMGUI_CONSTANTS_SIZE") == gpu::IMGUI_CONSTANTS_SIZE);
        CHECK(value_of(defines, "CONJURE_IMGUI_CONSTANTS_SIZE") == sizeof(gpu::imgui_constants));
        CHECK(value_of(defines, "CONJURE_IMGUI_FLAG_ENCODE_SRGB") == gpu::IMGUI_FLAG_ENCODE_SRGB);
        CHECK(value_of(defines, "CONJURE_IMGUI_FLAG_PREMULTIPLIED") == gpu::IMGUI_FLAG_PREMULTIPLIED);
        CHECK(offsetof(gpu::imgui_constants, flags) == 16);
        CHECK(std::is_trivially_copyable_v<gpu::imgui_constants>);
    }

    TEST_CASE("gpu_types - ui.hlsl defines the push-constant size, materials and flags the C++ side pushes") {
        // ui.hlsl declares its own push-constant block for imgui.hlsl's reason (docs/design/19_ui_system.md 13.3).
        const std::filesystem::path path = renderer_support::shader_source_directory() / "ui.hlsl";
        REQUIRE(std::filesystem::exists(path));
        const std::map<std::string, std::string> defines = read_defines(path);
        CHECK(value_of(defines, "CONJURE_UI_CONSTANTS_SIZE") == gpu::UI_CONSTANTS_SIZE);
        CHECK(value_of(defines, "CONJURE_UI_CONSTANTS_SIZE") == sizeof(gpu::ui_constants));
        CHECK(value_of(defines, "CONJURE_UI_MATERIAL_SOLID") == gpu::UI_MATERIAL_SOLID);
        CHECK(value_of(defines, "CONJURE_UI_MATERIAL_IMAGE") == gpu::UI_MATERIAL_IMAGE);
        CHECK(value_of(defines, "CONJURE_UI_MATERIAL_SDF_TEXT") == gpu::UI_MATERIAL_SDF_TEXT);
        CHECK(value_of(defines, "CONJURE_UI_MATERIAL_COVERAGE_TEXT") == gpu::UI_MATERIAL_COVERAGE_TEXT);
        CHECK(value_of(defines, "CONJURE_UI_FLAG_ENCODE_SRGB") == gpu::UI_FLAG_ENCODE_SRGB);
        CHECK(gpu::UI_MATERIAL_SOLID == static_cast<u32>(ui_material::SOLID));
        CHECK(gpu::UI_MATERIAL_IMAGE == static_cast<u32>(ui_material::IMAGE));
        CHECK(gpu::UI_MATERIAL_SDF_TEXT == static_cast<u32>(ui_material::SDF_TEXT));
        CHECK(gpu::UI_MATERIAL_COVERAGE_TEXT == static_cast<u32>(ui_material::COVERAGE_TEXT));
        CHECK(offsetof(gpu::ui_constants, material) == 8);
        CHECK(offsetof(gpu::ui_constants, flags) == 12);
        CHECK(offsetof(gpu::ui_constants, edgeGain) == 16);
        CHECK(std::is_trivially_copyable_v<gpu::ui_constants>);
    }

    TEST_CASE("gpu_types - the local shadow near plane define equals the C++ constant") {
        const std::filesystem::path path = renderer_support::shader_source_directory() / "shared" / "gpu_types.hlsli";
        const std::map<std::string, std::string> defines = read_defines(path);
        const auto found = defines.find("CONJURE_LOCAL_SHADOW_NEAR_PLANE");
        REQUIRE(found != defines.end());
        CHECK(std::stof(found->second) == doctest::Approx(gpu::LOCAL_SHADOW_NEAR_PLANE));
    }

    TEST_CASE("gpu_types - the define evaluator handles the expression forms the header uses") {
        std::map<std::string, std::string> defines = {};
        defines["A"] = "64";
        defines["B"] = "(2 * (A + 1))";
        defines["C"] = "0xFFFFFFFF";
        defines["D"] = "B - A / 2";
        define_evaluator evaluator(defines);
        CHECK(evaluator.evaluate("A") == 64);
        CHECK(evaluator.evaluate("B") == 130);
        CHECK(evaluator.evaluate("C") == 0xFFFFFFFF);
        CHECK(evaluator.evaluate("D") == 98);
        CHECK(evaluator.evaluate("(1 + 2) * 3") == 9);
        CHECK_FALSE(evaluator.evaluate("UNKNOWN").has_value());
        CHECK_FALSE(evaluator.evaluate("(1 + 2").has_value());
        CHECK_FALSE(evaluator.evaluate("1 / 0").has_value());
        CHECK_FALSE(evaluator.evaluate("").has_value());
    }

    TEST_CASE("gpu_types - the view constants lay out the shader's offsets and the instance stores matrix rows") {
        static_assert(offsetof(gpu::view_constants, cameraPosition) == 320, "cameraPosition");
        static_assert(offsetof(gpu::view_constants, counts) == 368, "counts");
        static_assert(offsetof(gpu::view_constants, flags) == 384, "flags");
        static_assert(offsetof(gpu::view_constants, cascadeClipFromWorld) == 480, "cascades");
        static_assert(offsetof(gpu::view_constants, shCoefficients) == 736, "sh");
        static_assert(offsetof(gpu::view_constants, exposureParams) == 848, "exposure");
        static_assert(sizeof(gpu::view_constants) == gpu::VIEW_CONSTANTS_SIZE, "size");
        static_assert(sizeof(gpu::instance) == 112, "instance");
        static_assert(offsetof(gpu::instance, colour) == 96, "colour after the normal rows");

        math::mat4 world = glm::translate(math::mat4(1.0f), math::vec3(1.0f, 2.0f, 3.0f));
        world = glm::scale(world, math::vec3(2.0f, 2.0f, 2.0f));
        const gpu::instance record = gpu::make_instance(world, 42, gpu::INSTANCE_FLAG_RECEIVES_SHADOWS);
        CHECK(record.colour == math::vec4(1.0f));
        const math::vec4 tint(1.0f, 0.25f, 0.0f, 0.5f);
        CHECK(gpu::make_instance(world, 42, 0, tint).colour == tint);
        // Rows of the world matrix: row i = (world[0][i], world[1][i], world[2][i], world[3][i]).
        CONJURE_CHECK_APPROX(record.world0, math::vec4(2.0f, 0.0f, 0.0f, 1.0f));
        CONJURE_CHECK_APPROX(record.world1, math::vec4(0.0f, 2.0f, 0.0f, 2.0f));
        CONJURE_CHECK_APPROX(record.world2, math::vec4(0.0f, 0.0f, 2.0f, 3.0f));
        // The normal matrix is the inverse transpose of the upper 3x3: a uniform scale of 2 becomes 0.5.
        CHECK(record.normal0.x == doctest::Approx(0.5f));
        CHECK(record.normal1.y == doctest::Approx(0.5f));
        CHECK(record.normal2.z == doctest::Approx(0.5f));
        CHECK(record.normal0.y == doctest::Approx(0.0f));
        // The entity id and the flags ride in the spare w components.
        CHECK(gpu::float_as_bits(record.normal0.w) == 42);
        CHECK(gpu::float_as_bits(record.normal1.w) == gpu::INSTANCE_FLAG_RECEIVES_SHADOWS);

        // A rotation keeps the normal matrix equal to the rotation.
        const math::mat4 rotation = glm::rotate(math::mat4(1.0f), math::HALF_PI, math::vec3(0.0f, 1.0f, 0.0f));
        const gpu::instance rotated = gpu::make_instance(rotation, 0, 0);
        CONJURE_CHECK_APPROX(math::vec3(rotated.normal0), math::vec3(rotation[0][0], rotation[1][0], rotation[2][0]));
        CONJURE_CHECK_APPROX(math::vec3(rotated.normal2), math::vec3(rotation[0][2], rotation[1][2], rotation[2][2]));
    }

    TEST_CASE("gpu_types - the HLSL view constants declare every C++ member at the same offset") {
        const std::filesystem::path path = renderer_support::shader_source_directory() / "shared" / "gpu_types.hlsli";
        std::ifstream stream(path);
        REQUIRE_MESSAGE(stream.is_open(), path.string());
        const hlsl_struct shader = read_hlsl_struct(stream, "gpu_view_constants");
        REQUIRE(shader.valid);

        const std::array<std::pair<std::string_view, usize>, 23> cpp = {{
          {"viewFromWorld", offsetof(gpu::view_constants, viewFromWorld)},
          {"clipFromView", offsetof(gpu::view_constants, clipFromView)},
          {"clipFromWorld", offsetof(gpu::view_constants, clipFromWorld)},
          {"worldFromClip", offsetof(gpu::view_constants, worldFromClip)},
          {"viewFromClip", offsetof(gpu::view_constants, viewFromClip)},
          {"cameraPosition", offsetof(gpu::view_constants, cameraPosition)},
          {"viewportSize", offsetof(gpu::view_constants, viewportSize)},
          {"nearFarExposure", offsetof(gpu::view_constants, nearFarExposure)},
          {"counts", offsetof(gpu::view_constants, counts)},
          {"flags", offsetof(gpu::view_constants, flags)},
          {"ssaoParams", offsetof(gpu::view_constants, ssaoParams)},
          {"environmentParams", offsetof(gpu::view_constants, environmentParams)},
          {"shadowParams", offsetof(gpu::view_constants, shadowParams)},
          {"postProcess", offsetof(gpu::view_constants, postProcess)},
          {"cascadeSplits", offsetof(gpu::view_constants, cascadeSplits)},
          {"cascadeClipFromWorld", offsetof(gpu::view_constants, cascadeClipFromWorld)},
          {"shCoefficients", offsetof(gpu::view_constants, shCoefficients)},
          {"exposureParams", offsetof(gpu::view_constants, exposureParams)},
          {"exposureParams2", offsetof(gpu::view_constants, exposureParams2)},
          {"shadowParams2", offsetof(gpu::view_constants, shadowParams2)},
          {"viewportRect", offsetof(gpu::view_constants, viewportRect)},
          {"antiAliasingParams", offsetof(gpu::view_constants, antiAliasingParams)},
          {"reserved", offsetof(gpu::view_constants, reserved)},
        }};
        REQUIRE(shader.members.size() == cpp.size());
        for (usize index = 0; index < cpp.size(); ++index) {
            const hlsl_member &member = shader.members[index];
            CAPTURE(index);
            CAPTURE(member.name);
            CHECK(member.name == cpp[index].first);
            CHECK(member.offset == cpp[index].second);
            // A comment that states an offset states the right one.
            if (member.commentOffset.has_value()) {
                CHECK(*member.commentOffset == member.offset);
            }
        }
        CHECK(shader.size == sizeof(gpu::view_constants));
    }

    TEST_CASE("gpu_types - the view constants carry the anti-aliasing lanes and the viewport rectangle") {
        // Anti-aliasing owns the vec4 at 896 (viewportRect) and the one at 912 (antiAliasingParams: MSAA sample
        // count, FXAA sub-pixel); exposureParams2.yzw carries the view's background colour. Six reserved vec4s
        // remain and the block stays 1024 bytes.
        CHECK(offsetof(gpu::view_constants, exposureParams2) == 864);
        CHECK(offsetof(gpu::view_constants, shadowParams2) == 880);
        CHECK(offsetof(gpu::view_constants, viewportRect) == 896);
        CHECK(offsetof(gpu::view_constants, antiAliasingParams) == 912);
        CHECK(offsetof(gpu::view_constants, reserved) == 928);
        CHECK(sizeof(gpu::view_constants::reserved) == 6 * sizeof(math::vec4));
        CHECK(sizeof(gpu::view_constants) == 1024);
        CHECK(gpu::VIEW_CONSTANTS_SIZE == 1024);
        const gpu::view_constants constants = {};
        CONJURE_CHECK_APPROX(constants.viewportRect, math::vec4(0.0f));
        CONJURE_CHECK_APPROX(constants.antiAliasingParams, math::vec4(0.0f));
        CONJURE_CHECK_APPROX(constants.exposureParams2, math::vec4(0.0f));
        CHECK(gpu::VIEW_FLAG_DEBUG_AO == 64);
    }

    TEST_CASE("gpu_types - read_hlsl_struct lays out arrays and refuses what it cannot size") {
        SUBCASE("members, arrays, blank lines and comment offsets") {
            std::istringstream source(
              "struct other {\n"
              "    float4 ignored;\n"
              "};\n"
              "struct sample {\n"
              "    float4x4 matrix;   // 0\n"
              "\n"
              "    float4 rows[3];    // 64: three rows\n"
              "    uint4 bits;        // no offset here\n"
              "    float4 tail[2];    // 128 .. 160\n"
              "};\n"
            );
            const hlsl_struct parsed = read_hlsl_struct(source, "sample");
            REQUIRE(parsed.valid);
            REQUIRE(parsed.members.size() == 4);
            CHECK(parsed.members[0].name == "matrix");
            CHECK(parsed.members[0].offset == 0);
            CHECK(parsed.members[0].commentOffset == usize{0});
            CHECK(parsed.members[1].name == "rows");
            CHECK(parsed.members[1].offset == 64);
            CHECK(parsed.members[1].size == 48);
            CHECK(parsed.members[1].commentOffset == usize{64});
            CHECK(parsed.members[2].name == "bits");
            CHECK(parsed.members[2].offset == 112);
            CHECK_FALSE(parsed.members[2].commentOffset.has_value());
            CHECK(parsed.members[3].offset == 128);
            CHECK(parsed.members[3].commentOffset == usize{128});
            CHECK(parsed.size == 160);
        }
        SUBCASE("a struct that is not there") {
            std::istringstream source("struct other {\n    float4 value;\n};\n");
            CHECK_FALSE(read_hlsl_struct(source, "sample").valid);
        }
        SUBCASE("a struct that is never closed") {
            std::istringstream source("struct sample {\n    float4 value;\n");
            CHECK_FALSE(read_hlsl_struct(source, "sample").valid);
        }
        SUBCASE("a member of a type it cannot size") {
            std::istringstream source("struct sample {\n    float3 value;\n};\n");
            CHECK_FALSE(read_hlsl_struct(source, "sample").valid);
        }
        SUBCASE("malformed declarations") {
            const std::array<std::string_view, 5> declarations = {{
              "float4 value",
              "float4 value[];",
              "float4 value[x];",
              "float4 value[2]x;",
              "float4 first; float4 second;",
            }};
            for (const std::string_view declaration : declarations) {
                CAPTURE(declaration);
                std::istringstream source("struct sample {\n    " + std::string(declaration) + "\n};\n");
                CHECK_FALSE(read_hlsl_struct(source, "sample").valid);
            }
        }
    }

    TEST_CASE("gpu_types - bits_as_float and float_as_bits reinterpret without conversion") {
        CHECK(gpu::float_as_bits(1.0f) == 0x3F800000u);
        CHECK(gpu::bits_as_float(0x3F800000u) == 1.0f);
        CHECK(gpu::float_as_bits(gpu::bits_as_float(0xDEADBEEFu)) == 0xDEADBEEFu);
        CHECK(gpu::float_as_bits(gpu::bits_as_float(0u)) == 0u);
        CHECK(gpu::float_as_bits(gpu::bits_as_float(0xFFFFFFFFu)) == 0xFFFFFFFFu);
        CHECK(gpu::float_as_bits(-0.0f) == 0x80000000u);
    }
}
