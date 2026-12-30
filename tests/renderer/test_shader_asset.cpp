#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "renderer_test_support.h"

#include "conjure/renderer/renderer_error.h"
#include "conjure/renderer/shader_asset.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/shader_library.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// shader_asset.h (docs/design/02_renderer.md 4.2, 3.12, R18): the table of built-in programs (the shaders
// the renderer loads, the four anti-aliasing programs included; test_pipeline_cache.cpp holds the pipelines
// against it), its agreement with the compiled index, the validation of a shader library against a program, and
// properties of the SPIR-V the build writes for those programs that the Vulkan backend depends on and the
// null device cannot see (code sweep W5-VULKAN-MESHES): matrices laid out row by row as the DXIL build reads them,
// push-constant blocks without a binding, no opaque stores and storage images matching their views. The SPIR-V
// case scans the blobs of the index; a build without the Vulkan backend writes none and the case says so.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;
using namespace conjure::testing::renderer_support;

namespace {

    // SPIR-V 1.x numbers of the words the scan reads (the SPIR-V specification, sections 2.3 and 3).
    constexpr u32 SPIRV_MAGIC = 0x07230203u;
    constexpr usize SPIRV_HEADER_WORDS = 5;
    constexpr u32 OP_TYPE_IMAGE = 25;
    constexpr u32 OP_TYPE_SAMPLER = 26;
    constexpr u32 OP_TYPE_SAMPLED_IMAGE = 27;
    constexpr u32 OP_TYPE_ARRAY = 28;
    constexpr u32 OP_TYPE_RUNTIME_ARRAY = 29;
    constexpr u32 OP_TYPE_POINTER = 32;
    constexpr u32 OP_FUNCTION_PARAMETER = 55;
    constexpr u32 OP_VARIABLE = 59;
    constexpr u32 OP_STORE = 62;
    constexpr u32 OP_ACCESS_CHAIN = 65;
    constexpr u32 OP_IN_BOUNDS_ACCESS_CHAIN = 66;
    constexpr u32 OP_DECORATE = 71;
    constexpr u32 OP_MEMBER_DECORATE = 72;
    constexpr u32 DECORATION_ROW_MAJOR = 4;
    constexpr u32 DECORATION_COL_MAJOR = 5;
    constexpr u32 DECORATION_BINDING = 33;
    constexpr u32 DECORATION_DESCRIPTOR_SET = 34;
    constexpr u32 STORAGE_CLASS_PUSH_CONSTANT = 9;
    constexpr u32 IMAGE_FORMAT_RGBA16F = 2;
    constexpr u32 IMAGE_FORMAT_R16F = 9;
    constexpr u32 IMAGE_FORMAT_R8 = 15;
    constexpr u32 UAV_BINDING_BASE = 384;   // ConjureShaders.cmake and NVRHI's VulkanBindingOffsets

    /// <summary>
    /// What scan_spirv found in one module. SPIR-V names a matrix member's layout from its own column-major view of
    /// HLSL's transposed matrices: an HLSL matrix read row by row (the DXIL build's -Zpr, common.hlsli's pragma) is
    /// ColMajor, one read column by column RowMajor.
    /// </summary>
    struct spirv_scan {
        bool wellFormed = false;
        u32 rowMajorMembers = 0;        // matrix members decorated RowMajor
        u32 colMajorMembers = 0;        // matrix members decorated ColMajor
        u32 boundPushConstants = 0;     // Binding or DescriptorSet decorations on a PushConstant variable
        u32 opaqueStores = 0;           // OpStore through a pointer to an image, sampler or sampled image (or arrays)
        usize storageImageCount = 0;    // storage image bindings across all descriptor sets
        std::unordered_map<u32, u32> storageImages = {};   // set zero binding -> OpTypeImage format
    };

    /// <summary>
    /// Reads 'words' as a SPIR-V module and counts the layouts and violations of spirv_scan. A module that does not
    /// start with the SPIR-V magic number or whose instructions overrun it is not well-formed and counts nothing.
    /// </summary>
    [[nodiscard]] spirv_scan scan_spirv(std::span<const u32> words) {
        spirv_scan scan = {};
        if (words.size() < SPIRV_HEADER_WORDS || words[0] != SPIRV_MAGIC) {
            return scan;
        }
        std::unordered_map<u32, u32> typeOpcodes = {};       // type id -> its OpType* opcode
        std::unordered_map<u32, u32> elementTypes = {};      // array type id -> element type id
        std::unordered_map<u32, u32> pointeeTypes = {};      // pointer type id -> pointee type id
        std::unordered_map<u32, u32> resultTypes = {};       // pointer-valued result id -> its pointer type id
        std::unordered_set<u32> pushConstants = {};          // PushConstant variable ids
        std::unordered_map<u32, u32> storageFormats = {};   // image type id -> format
        std::unordered_map<u32, u32> bindings = {};         // variable id -> binding
        std::unordered_set<u32> setZero = {};
        std::vector<u32> boundTargets = {};                  // targets of Binding and DescriptorSet decorations
        std::vector<u32> storedPointers = {};                // pointer operands of every OpStore
        u32 rowMajor = 0;
        u32 colMajor = 0;
        usize position = SPIRV_HEADER_WORDS;
        while (position < words.size()) {
            const u32 wordCount = words[position] >> 16u;
            const u32 opcode = words[position] & 0xFFFFu;
            if (wordCount == 0 || position + wordCount > words.size()) {
                return scan;
            }
            const std::span<const u32> operands = words.subspan(position + 1, wordCount - 1);
            position += wordCount;
            if ((opcode == OP_TYPE_IMAGE || opcode == OP_TYPE_SAMPLER || opcode == OP_TYPE_SAMPLED_IMAGE) &&
                !operands.empty()) {
                typeOpcodes[operands[0]] = opcode;
                if (opcode == OP_TYPE_IMAGE && operands.size() >= 8 && operands[6] == 2) {
                    // Sampled = 2 denotes a storage image. Include Unknown (0) so it fails a typed view check.
                    storageFormats[operands[0]] = operands[7];
                }
            } else if ((opcode == OP_TYPE_ARRAY || opcode == OP_TYPE_RUNTIME_ARRAY) && operands.size() >= 2) {
                typeOpcodes[operands[0]] = opcode;
                elementTypes[operands[0]] = operands[1];
            } else if (opcode == OP_TYPE_POINTER && operands.size() >= 3) {
                pointeeTypes[operands[0]] = operands[2];
            } else if (opcode == OP_VARIABLE && operands.size() >= 3) {
                resultTypes[operands[1]] = operands[0];
                if (operands[2] == STORAGE_CLASS_PUSH_CONSTANT) {
                    pushConstants.insert(operands[1]);
                }
            } else if ((opcode == OP_ACCESS_CHAIN || opcode == OP_IN_BOUNDS_ACCESS_CHAIN ||
                        opcode == OP_FUNCTION_PARAMETER) && operands.size() >= 2) {
                resultTypes[operands[1]] = operands[0];
            } else if (opcode == OP_STORE && operands.size() >= 2) {
                storedPointers.push_back(operands[0]);
            } else if (opcode == OP_DECORATE && operands.size() >= 2) {
                if (operands[1] == DECORATION_BINDING || operands[1] == DECORATION_DESCRIPTOR_SET) {
                    boundTargets.push_back(operands[0]);
                }
                if (operands.size() >= 3 && operands[1] == DECORATION_BINDING) {
                    bindings[operands[0]] = operands[2];
                } else if (operands.size() >= 3 && operands[1] == DECORATION_DESCRIPTOR_SET && operands[2] == 0) {
                    setZero.insert(operands[0]);
                }
            } else if (opcode == OP_MEMBER_DECORATE && operands.size() >= 3) {
                rowMajor += operands[2] == DECORATION_ROW_MAJOR ? 1u : 0u;
                colMajor += operands[2] == DECORATION_COL_MAJOR ? 1u : 0u;
            }
        }

        // Decorations precede the types and variables they name, and a store follows its pointer, so both are
        // resolved once the whole module is read.
        const auto isOpaque = [&](u32 type) {
            for (usize depth = 0; depth < words.size(); ++depth) {
                const auto found = typeOpcodes.find(type);
                if (found == typeOpcodes.end()) {
                    return false;
                }
                if (found->second != OP_TYPE_ARRAY && found->second != OP_TYPE_RUNTIME_ARRAY) {
                    return true;
                }
                type = elementTypes[type];
            }
            return false;
        };
        scan.wellFormed = true;
        scan.rowMajorMembers = rowMajor;
        scan.colMajorMembers = colMajor;
        for (const auto &[variable, binding] : bindings) {
            const auto pointer = resultTypes.find(variable);
            if (pointer == resultTypes.end()) {
                continue;
            }
            const auto image = pointeeTypes.find(pointer->second);
            if (image == pointeeTypes.end()) {
                continue;
            }
            u32 type = image->second;
            for (usize depth = 0; depth < elementTypes.size() && elementTypes.contains(type); ++depth) {
                type = elementTypes.at(type);
            }
            const auto format = storageFormats.find(type);
            if (format == storageFormats.end()) {
                continue;
            }
            ++scan.storageImageCount;
            if (setZero.contains(variable)) {
                scan.storageImages.emplace(binding, format->second);
            }
        }
        for (const u32 target : boundTargets) {
            scan.boundPushConstants += pushConstants.contains(target) ? 1u : 0u;
        }
        for (const u32 pointer : storedPointers) {
            const auto pointerType = resultTypes.find(pointer);
            if (pointerType == resultTypes.end()) {
                continue;
            }
            const auto pointee = pointeeTypes.find(pointerType->second);
            if (pointee != pointeeTypes.end() && isOpaque(pointee->second)) {
                ++scan.opaqueStores;
            }
        }
        return scan;
    }

    /// <summary>
    /// One SPIR-V blob of the compiled index, scanned: its file name (for CAPTURE) and what scan_spirv found in it.
    /// </summary>
    struct scanned_blob {
        std::string name = "";
        spirv_scan scan = {};
    };

    /// <summary>
    /// Reads and scans every SPIR-V blob the index of conjure_shaders lists (none when the build writes no SPIR-V,
    /// CONJURE_RHI_VULKAN off). Fails the case when the index or a listed blob cannot be read, or a blob is not a
    /// whole number of words or not a well-formed module.
    /// </summary>
    [[nodiscard]] std::vector<scanned_blob> scanned_spirv_blobs() {
        const std::filesystem::path directory = shader_directory();
        REQUIRE_FALSE(directory.empty());
        const core::result<core::json::document> index = core::json::document::parse_file(directory / "index.json");
        CONJURE_REQUIRE_OK(index);
        std::vector<scanned_blob> blobs = {};
        for (const core::json::value entry : index->root()["shaders"]) {
            const std::string_view blobName = entry["spirv"].as_string();
            if (blobName.empty()) {
                continue;
            }
            CAPTURE(blobName);
            std::ifstream stream(directory / std::filesystem::path(blobName), std::ios::binary);
            REQUIRE(stream.is_open());
            const std::vector<char> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
            REQUIRE_FALSE(bytes.empty());
            REQUIRE(bytes.size() % sizeof(u32) == 0);
            std::vector<u32> words(bytes.size() / sizeof(u32), 0u);
            std::memcpy(words.data(), bytes.data(), bytes.size());
            scanned_blob blob = {};
            blob.name = std::string(blobName);
            blob.scan = scan_spirv(words);
            REQUIRE(blob.scan.wellFormed);
            blobs.push_back(std::move(blob));
        }
        return blobs;
    }

    /// <summary>
    /// A minimal module for the scan's own cases: the header followed by 'instructions', each given as its opcode
    /// and operands (the word count is added).
    /// </summary>
    [[nodiscard]] std::vector<u32> spirv_module(std::span<const std::vector<u32>> instructions) {
        std::vector<u32> words = {SPIRV_MAGIC, 0x00010500u, 0u, 100u, 0u};
        for (const std::vector<u32> &instruction : instructions) {
            REQUIRE_FALSE(instruction.empty());
            const u32 wordCount = static_cast<u32>(instruction.size());
            words.push_back((wordCount << 16u) | instruction[0]);
            words.insert(words.end(), instruction.begin() + 1, instruction.end());
        }
        return words;
    }
}

TEST_SUITE("renderer/shader_asset") {

    TEST_CASE("shader_asset - built_in_programs lists every pass program once") {
        const std::span<const shader_program_desc> programs = shader_asset::built_in_programs();
        CHECK(programs.size() == 37);
        std::set<std::string> keys = {};
        for (const shader_program_desc &program : programs) {
            CHECK_FALSE(program.name.empty());
            const bool compute = !program.computeEntry.empty();
            const bool graphics = !program.vertexEntry.empty();
            CHECK(compute != graphics);
            if (compute) {
                CHECK(program.pixelEntry.empty());
                CHECK(program.vertexEntry.empty());
            }
            keys.insert(program.name + "|" + program.pixelDefines + "|" + program.vertexDefines);
        }
        CHECK(keys.size() == programs.size());
        // The permutation axes of the mesh passes are present.
        CHECK(keys.contains("forward_pbr|ALPHA_MASK=0|"));
        CHECK(keys.contains("forward_pbr|ALPHA_MASK=1|"));
        CHECK(keys.contains("shadow_depth||ALPHA_MASK=0"));
        CHECK(keys.contains("shadow_depth|ALPHA_MASK=1|ALPHA_MASK=1"));
        CHECK(keys.contains("depth_prepass|ALPHA_MASK=1|"));
        CHECK(keys.contains("light_cull||"));
        CHECK(keys.contains("ssao_gtao||"));
        CHECK(keys.contains("bloom_up||"));
        CHECK(keys.contains("tonemap||"));
        // The blit exists plain and encoding sRGB for targets that store display values (code sweep F400).
        CHECK(keys.contains("blit|ENCODE_SRGB=0|"));
        CHECK(keys.contains("blit|ENCODE_SRGB=1|"));
        // The back-buffer clear of a swapchain whose back buffers are not transfer destinations (code sweep F374).
        CHECK(keys.contains("clear||"));
        CHECK(keys.contains("imgui||"));
        CHECK(keys.contains("ibl_brdf_lut||"));
        CHECK(keys.contains("skylight||"));
        CHECK(keys.contains("skylight_transmission||"));
        CHECK(keys.contains("skylight_multiple||"));
        CHECK(keys.contains("skylight_table||"));
        CHECK(keys.contains("skylight_diffuse||"));
        CHECK(keys.contains("skylight_specular||"));
    }

    TEST_CASE("shader_asset - the Scene outline reuses the sprite vertex stage with a separate mask pixel stage") {
        for (const std::string_view name : {"selection_mesh", "selection_edge"}) {
            CAPTURE(name);
            const core::result<shader_asset> found = shader_asset::find_built_in(name);
            CONJURE_REQUIRE_OK(found);
            CHECK(found.value().desc().vertexEntry == "vs_main");
            CHECK(found.value().desc().pixelEntry == "ps_main");
        }
        const core::result<shader_asset> sprite = shader_asset::find_built_in("sprite");
        const core::result<shader_asset> mask = shader_asset::find_built_in("sprite", "SELECTION=1");
        CONJURE_REQUIRE_OK(sprite);
        CONJURE_REQUIRE_OK(mask);
        CHECK(mask.value().desc().vertexEntry == sprite.value().desc().vertexEntry);
        CHECK(mask.value().desc().vertexDefines == sprite.value().desc().vertexDefines);
        CHECK(mask.value().desc().pixelEntry == "ps_selection");
        CHECK(sprite.value().desc().pixelEntry == "ps_main");
    }

    TEST_CASE("shader_asset - the anti-aliasing programs are listed with their stages") {
        // Anti-aliasing design 2.4: the MSAA light cull and the HDR resolve are compute programs (the
        // sample count is a program, not a permutation: compute stages take no defines), the depth
        // resolve and FXAA are fullscreen vertex + pixel programs. None has a permutation axis.
        struct expected_program {
            std::string_view name = {};
            std::string_view vertexEntry = {};
            std::string_view pixelEntry = {};
            std::string_view computeEntry = {};
        };
        const std::array<expected_program, 4> expected = {{
          {"light_cull_msaa", "", "", "cs_main"},
          {"msaa_depth_resolve", "vs_main", "ps_main", ""},
          {"msaa_hdr_resolve", "", "", "cs_main"},
          {"fxaa", "vs_main", "ps_main", ""},
        }};
        for (const expected_program &program : expected) {
            CAPTURE(program.name);
            const core::result<shader_asset> found = shader_asset::find_built_in(program.name);
            CONJURE_REQUIRE_OK(found);
            const shader_program_desc &desc = found.value().desc();
            CHECK(desc.vertexEntry == program.vertexEntry);
            CHECK(desc.pixelEntry == program.pixelEntry);
            CHECK(desc.computeEntry == program.computeEntry);
            CHECK(desc.pixelDefines.empty());
            CHECK(desc.vertexDefines.empty());
            // No permutation of them exists: ALPHA_MASK stays the only axis (R7).
            CONJURE_CHECK_ERROR(
              shader_asset::find_built_in(program.name, "ALPHA_MASK=1"),
              core::error_code::NOT_FOUND
            );
        }
    }

    TEST_CASE("shader_asset - find_built_in matches name and permutation, NOT_FOUND otherwise") {
        core::result<shader_asset> forward = shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=1");
        CONJURE_REQUIRE_OK(forward);
        CHECK(forward.value().desc().name == "forward_pbr");
        CHECK(forward.value().desc().vertexEntry == "vs_main");
        CHECK(forward.value().desc().pixelEntry == "ps_main");
        CHECK(forward.value().desc().pixelDefines == "ALPHA_MASK=1");
        core::result<shader_asset> cull = shader_asset::find_built_in("light_cull");
        CONJURE_REQUIRE_OK(cull);
        CHECK(cull.value().desc().computeEntry == "cs_main");
        core::result<shader_asset> depthOnly = shader_asset::find_built_in("shadow_depth", "", "ALPHA_MASK=0");
        CONJURE_REQUIRE_OK(depthOnly);
        CHECK(depthOnly.value().desc().pixelEntry.empty());
        CONJURE_CHECK_ERROR(shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=2"), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(shader_asset::find_built_in("forward_pbr"), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(shader_asset::find_built_in("raytrace"), core::error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(shader_asset::find_built_in(""), core::error_code::NOT_FOUND);
        const shader_asset copy = forward.value();
        CHECK(copy == forward.value());
        CHECK_FALSE(copy == cull.value());
        CHECK(shader_asset().desc() == shader_program_desc());
    }

    TEST_CASE("shader_asset - validate succeeds for every built-in program against the compiled index") {
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        for (const shader_program_desc &program : shader_asset::built_in_programs()) {
            CAPTURE(program.name);
            CAPTURE(program.pixelDefines);
            CONJURE_CHECK_OK(shader_asset(program).validate(*shaders));
        }
    }

    TEST_CASE("shader_asset - the built-in programs and the compiled index list the same shaders") {
        // Two lists remain (design R18): engine/shaders/CMakeLists.txt, which the index is built from,
        // and the built-in table. "validate succeeds for every built-in program" proves every stage of
        // the table is compiled; this case proves nothing else is, apart from the rhi module's own
        // fullscreen-triangle pair.
        std::unique_ptr<rhi::device> device = make_device();
        std::unique_ptr<rhi::shader_library> shaders = open_shaders(*device);
        std::set<std::string> stages = {};
        const auto add = [&stages](const std::string &name, const std::string &entry, const std::string &defines) {
            if (!entry.empty()) {
                stages.insert(name + "/" + entry + "[" + defines + "]");
            }
        };
        for (const shader_program_desc &program : shader_asset::built_in_programs()) {
            CAPTURE(program.name);
            CHECK(program.name != "fullscreen_triangle");
            add(program.name, program.vertexEntry, program.vertexDefines);
            add(program.name, program.pixelEntry, program.pixelDefines);
            add(program.name, program.computeEntry, "");
        }
        CHECK(shaders->contains({"fullscreen_triangle", "vs_main", ""}));
        CHECK(shaders->contains({"fullscreen_triangle", "ps_main", ""}));
        CHECK(shaders->entry_count() == stages.size() + 2);
    }

    TEST_CASE("shader_asset - validate fails with SHADER_NOT_FOUND naming the missing key") {
        temp_directory directory("shaders");
        std::unique_ptr<rhi::device> device = make_device();
        SUBCASE("an empty index lacks the first stage: the vertex stage, or the compute stage of a compute program") {
            std::unique_ptr<rhi::shader_library> empty = open_written_shaders(*device, directory);
            core::result<shader_asset> forward = shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=0");
            CONJURE_REQUIRE_OK(forward);
            const core::result<void> validated = forward.value().validate(*empty);
            CONJURE_CHECK_ERROR(validated, renderer_error::SHADER_NOT_FOUND);
            CHECK(validated.get_error().message().find("forward_pbr") != std::string::npos);
            CHECK(validated.get_error().message().find("vs_main") != std::string::npos);
            core::result<shader_asset> bloom = shader_asset::find_built_in("bloom_down");
            CONJURE_REQUIRE_OK(bloom);
            const core::result<void> bloomValidated = bloom.value().validate(*empty);
            CONJURE_CHECK_ERROR(bloomValidated, renderer_error::SHADER_NOT_FOUND);
            CHECK(bloomValidated.get_error().message().find("cs_main") != std::string::npos);
        }
        SUBCASE("a program with its vertex stage but another pixel permutation names the pixel key") {
            const std::array<index_stage, 2> stages = {{
              {"forward_pbr", "vs_main", "vertex", ""},
              {"forward_pbr", "ps_main", "pixel", "ALPHA_MASK=1"},
            }};
            std::unique_ptr<rhi::shader_library> partial = open_written_shaders(*device, directory, stages);
            core::result<shader_asset> masked = shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=1");
            CONJURE_REQUIRE_OK(masked);
            CONJURE_CHECK_OK(masked.value().validate(*partial));
            core::result<shader_asset> solid = shader_asset::find_built_in("forward_pbr", "ALPHA_MASK=0");
            CONJURE_REQUIRE_OK(solid);
            const core::result<void> validated = solid.value().validate(*partial);
            CONJURE_CHECK_ERROR(validated, renderer_error::SHADER_NOT_FOUND);
            const std::string message = validated.get_error().message();
            CHECK(message.find("shader 'forward_pbr'") != std::string::npos);
            CHECK(message.find("entry 'ps_main'") != std::string::npos);
            CHECK(message.find("defines 'ALPHA_MASK=0'") != std::string::npos);
        }
    }

    TEST_CASE("shader_asset - validate reads the index only, a listed blob whose file is missing still validates") {
        temp_directory directory("listed_shaders");
        std::unique_ptr<rhi::device> device = make_device();
        const std::array<index_stage, 1> stages = {{{"light_cull", "cs_main", "compute", "", false}}};
        std::unique_ptr<rhi::shader_library> listed = open_written_shaders(*device, directory, stages);
        core::result<shader_asset> cull = shader_asset::find_built_in("light_cull");
        CONJURE_REQUIRE_OK(cull);
        CONJURE_CHECK_OK(cull.value().validate(*listed));
        CHECK(listed->loaded_blob_count() == 0);
    }

    TEST_CASE("shader_asset - the SPIR-V scan counts matrix layouts, bound push constants and opaque stores") {
        SUBCASE("a module without the magic number or with an overrunning instruction is not well-formed") {
            const std::array<u32, 5> foreign = {0x03022307u, 0u, 0u, 1u, 0u};
            CHECK_FALSE(scan_spirv(foreign).wellFormed);
            CHECK_FALSE(scan_spirv(std::span<const u32>()).wellFormed);
            std::vector<u32> overrun = spirv_module(std::vector<std::vector<u32>>{});
            overrun.push_back((4u << 16u) | OP_DECORATE);   // claims four words, has one
            CHECK_FALSE(scan_spirv(overrun).wellFormed);
        }
        SUBCASE("an empty module is well-formed and clean") {
            const spirv_scan scan = scan_spirv(spirv_module(std::vector<std::vector<u32>>{}));
            CHECK(scan.wellFormed);
            CHECK(scan.rowMajorMembers == 0);
            CHECK(scan.colMajorMembers == 0);
            CHECK(scan.boundPushConstants == 0);
            CHECK(scan.opaqueStores == 0);
        }
        SUBCASE("member layouts are counted by decoration") {
            const std::vector<std::vector<u32>> instructions = {
              {OP_MEMBER_DECORATE, 10, 0, DECORATION_ROW_MAJOR},
              {OP_MEMBER_DECORATE, 10, 1, DECORATION_COL_MAJOR},
              {OP_MEMBER_DECORATE, 10, 2, DECORATION_COL_MAJOR},
            };
            const spirv_scan scan = scan_spirv(spirv_module(instructions));
            CHECK(scan.rowMajorMembers == 1);
            CHECK(scan.colMajorMembers == 2);
        }
        SUBCASE("a binding counts on a push-constant variable and not on a uniform one") {
            const std::vector<std::vector<u32>> instructions = {
              {OP_DECORATE, 20, DECORATION_BINDING, 1},
              {OP_DECORATE, 20, DECORATION_DESCRIPTOR_SET, 0},
              {OP_DECORATE, 21, DECORATION_BINDING, 256},
              {OP_TYPE_POINTER, 30, STORAGE_CLASS_PUSH_CONSTANT, 40},
              {OP_TYPE_POINTER, 31, 2, 40},
              {OP_VARIABLE, 30, 20, STORAGE_CLASS_PUSH_CONSTANT},
              {OP_VARIABLE, 31, 21, 2},
            };
            CHECK(scan_spirv(spirv_module(instructions)).boundPushConstants == 2);
        }
        SUBCASE("a store into a function variable of an image, a sampler or an array of images counts") {
            const std::vector<std::vector<u32>> instructions = {
              {OP_TYPE_IMAGE, 50, 1, 1, 0, 0, 0, 1, 0},
              {OP_TYPE_SAMPLER, 51},
              {OP_TYPE_ARRAY, 52, 50, 60},
              {OP_TYPE_POINTER, 53, 7, 50},
              {OP_TYPE_POINTER, 54, 7, 51},
              {OP_TYPE_POINTER, 55, 7, 52},
              {OP_TYPE_POINTER, 56, 7, 61},
              {OP_VARIABLE, 53, 70, 7},
              {OP_VARIABLE, 54, 71, 7},
              {OP_VARIABLE, 55, 72, 7},
              {OP_VARIABLE, 56, 73, 7},
              {OP_STORE, 70, 80},
              {OP_STORE, 71, 81},
              {OP_STORE, 72, 82},
              {OP_STORE, 73, 83},   // a store of a float (type 61 is no opaque type) does not count
              {OP_STORE, 99, 84},   // nor one through a pointer the module never typed
            };
            CHECK(scan_spirv(spirv_module(instructions)).opaqueStores == 3);
        }
    }

    TEST_CASE("regression - #248 each SSAO blur direction has its own compute entry") {
        const auto horizontal = shader_asset::find_built_in("ssao_blur_h");
        const auto vertical = shader_asset::find_built_in("ssao_blur_v");
        CONJURE_REQUIRE_OK(horizontal);
        CONJURE_REQUIRE_OK(vertical);
        CHECK(horizontal->desc().computeEntry == "cs_horizontal");
        CHECK(vertical->desc().computeEntry == "cs_vertical");
    }

    TEST_CASE("shader_asset - the SPIR-V scan distinguishes typed and untyped storage images from sampled images") {
        const std::vector<std::vector<u32>> instructions = {
          {OP_DECORATE, 20, DECORATION_DESCRIPTOR_SET, 0},
          {OP_DECORATE, 20, DECORATION_BINDING, UAV_BINDING_BASE},
          {OP_DECORATE, 21, DECORATION_BINDING, UAV_BINDING_BASE + 1},
          {OP_DECORATE, 21, DECORATION_DESCRIPTOR_SET, 0},
          {OP_DECORATE, 22, DECORATION_BINDING, 0},
          {OP_DECORATE, 22, DECORATION_DESCRIPTOR_SET, 0},
          {OP_TYPE_IMAGE, 40, 1, 1, 0, 0, 0, 2, IMAGE_FORMAT_R16F},
          {OP_TYPE_IMAGE, 41, 1, 1, 0, 0, 0, 2, 0},
          {OP_TYPE_IMAGE, 42, 1, 1, 0, 0, 0, 1, 0},
          {OP_TYPE_POINTER, 30, 0, 40},
          {OP_TYPE_POINTER, 31, 0, 41},
          {OP_TYPE_POINTER, 32, 0, 42},
          {OP_VARIABLE, 30, 20, 0},
          {OP_VARIABLE, 31, 21, 0},
          {OP_VARIABLE, 32, 22, 0},
        };
        const spirv_scan scan = scan_spirv(spirv_module(instructions));
        REQUIRE(scan.storageImages.size() == 2);
        CHECK(scan.storageImages.at(UAV_BINDING_BASE) == IMAGE_FORMAT_R16F);
        CHECK(scan.storageImages.at(UAV_BINDING_BASE + 1) == 0);
    }

    TEST_CASE("shader_asset - the SPIR-V image count includes bindings outside set zero and shared image types") {
        const std::vector<std::vector<u32>> instructions = {
          {OP_DECORATE, 20, DECORATION_DESCRIPTOR_SET, 0},
          {OP_DECORATE, 20, DECORATION_BINDING, UAV_BINDING_BASE},
          {OP_DECORATE, 21, DECORATION_DESCRIPTOR_SET, 1},
          {OP_DECORATE, 21, DECORATION_BINDING, UAV_BINDING_BASE},
          {OP_DECORATE, 22, DECORATION_DESCRIPTOR_SET, 1},
          {OP_DECORATE, 22, DECORATION_BINDING, UAV_BINDING_BASE + 1},
          {OP_TYPE_IMAGE, 40, 1, 1, 0, 0, 0, 2, IMAGE_FORMAT_R16F},
          {OP_TYPE_RUNTIME_ARRAY, 41, 40},
          {OP_TYPE_POINTER, 30, 0, 40},
          {OP_TYPE_POINTER, 31, 0, 41},
          {OP_VARIABLE, 30, 20, 0},
          {OP_VARIABLE, 30, 21, 0},
          {OP_VARIABLE, 31, 22, 0},
        };
        const spirv_scan scan = scan_spirv(spirv_module(instructions));
        CHECK(scan.storageImageCount == 3);
        REQUIRE(scan.storageImages.size() == 1);
        CHECK(scan.storageImages.at(UAV_BINDING_BASE) == IMAGE_FORMAT_R16F);
    }

    TEST_CASE("regression - #248 Vulkan storage images match the views used for SSAO, bloom, HDR resolve, and the "
      "sky") {
        if (!rhi::is_backend_compiled(rhi::graphics_backend::VULKAN)) {
            MESSAGE("the Vulkan backend is not compiled (CONJURE_RHI_VULKAN off): the build writes no SPIR-V to scan");
            return;
        }
        const std::vector<scanned_blob> scans = scanned_spirv_blobs();
        // Every storage image in the index must have a format assertion below, even when the compiler has
        // inferred a concrete format for a missing annotation.
        usize storageImageCount = 0;
        for (const scanned_blob &blob : scans) {
            storageImageCount += blob.scan.storageImageCount;
        }
        CHECK(storageImageCount == 11);
        const auto checkImage = [&scans](std::string_view name, u32 slot, u32 format) {
            CAPTURE(name);
            CAPTURE(slot);
            for (const scanned_blob &blob : scans) {
                if (blob.name == name) {
                    const auto image = blob.scan.storageImages.find(UAV_BINDING_BASE + slot);
                    REQUIRE(image != blob.scan.storageImages.end());
                    CHECK(image->second == format);
                    return;
                }
            }
            FAIL("missing compute shader in the Vulkan index");
        };
        checkImage("ssao_gtao.cs_main.spv", 0, IMAGE_FORMAT_R16F);
        checkImage("ssao_gtao.cs_main.spv", 1, IMAGE_FORMAT_R16F);
        checkImage("ssao_blur_h.cs_horizontal.spv", 0, IMAGE_FORMAT_R16F);
        checkImage("ssao_blur_v.cs_vertical.spv", 0, IMAGE_FORMAT_R8);
        checkImage("bloom_down.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("bloom_up.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("msaa_hdr_resolve.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("skylight_transmission.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("skylight_multiple.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("skylight_table.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
        checkImage("skylight_specular.cs_main.spv", 0, IMAGE_FORMAT_RGBA16F);
    }

    TEST_CASE("regression - code sweep W5-VULKAN-MESHES the SPIR-V of every blob reads matrices row by row, binds no "
              "push-constant block and stores no texture or sampler") {
        if (!rhi::is_backend_compiled(rhi::graphics_backend::VULKAN)) {
            MESSAGE("the Vulkan backend is not compiled (CONJURE_RHI_VULKAN off): the build writes no SPIR-V to scan");
            return;
        }
        const std::vector<scanned_blob> scans = scanned_spirv_blobs();
        REQUIRE_FALSE(scans.empty());   // the Vulkan backend's build writes a SPIR-V blob for every program
        SUBCASE("every buffer matrix is laid out row by row as the DXIL build reads it") {
            u32 colMajor = 0;
            for (const scanned_blob &blob : scans) {
                CAPTURE(blob.name);
                CHECK(blob.scan.rowMajorMembers == 0);
                colMajor += blob.scan.colMajorMembers;
            }
            CHECK(colMajor > 0);   // the scan saw matrices at all: forward_pbr's view constants hold several
        }
        SUBCASE("no push-constant block carries a descriptor binding") {
            for (const scanned_blob &blob : scans) {
                CAPTURE(blob.name);
                CHECK(blob.scan.boundPushConstants == 0);
            }
        }
        SUBCASE("no texture or sampler is stored into a variable") {
            for (const scanned_blob &blob : scans) {
                CAPTURE(blob.name);
                CHECK(blob.scan.opaqueStores == 0);
            }
        }
    }
}
