#include "conjure/testing/doctest.h"
#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/truetype_builder.h"
#include "fake_glyph_rasteriser.h"
#include "freetype_component_hash.h"
#include "freetype_test_support.h"

#include "text/freetype/freetype_component.h"
#include "text/glyph_rasteriser.h"

#include "conjure/text/font_document.h"
#include "conjure/text/opentype_font.h"
#include "conjure/text/register.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/memory/tracked_allocation.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// The conjure_freetype component (docs/design/19_ui_system.md 12.1.6, 12.1.15, 21.1): its identity, the C boundary
// with every byte allocated and freed through the services, the engine's install with the identity check, the
// refusal corpus and 10,000 mutated fonts.

using namespace conjure;
using namespace conjure::text;
using namespace conjure::text::testing;
using conjure::testing::glyph_id;
using conjure::testing::ligature_font_options;
using conjure::testing::ligature_glyph;
using conjure::testing::make_ligature_font;
using conjure::testing::stress_glyph;
using conjure::testing::stress_glyph_id;

namespace {

    // Services that count and remember every block they hand out, so a case can tell that the component frees only
    // what it allocated and leaves nothing behind.
    struct counting_services {
        std::unordered_set<void *> live = {};
        u64 allocations = 0;
        u64 bytesAllocated = 0;
        u64 frees = 0;
        u64 foreignFrees = 0;
        std::vector<std::string> messages = {};
        conjure_freetype_services table = {};

        counting_services() {
            table.user_data = this;
            table.allocate = [](void *user, std::size_t size, std::size_t alignment) -> void * {
                counting_services &self = *static_cast<counting_services *>(user);
                void *block = core::memory::tracked_allocate(size, alignment);
                if (block != nullptr) {
                    ++self.allocations;
                    self.bytesAllocated += size;
                    self.live.insert(block);
                }
                return block;
            };
            table.free = [](void *user, void *pointer) {
                counting_services &self = *static_cast<counting_services *>(user);
                if (pointer == nullptr) {
                    return;
                }
                ++self.frees;
                if (self.live.erase(pointer) == 0) {
                    ++self.foreignFrees;
                    return;
                }
                core::memory::tracked_free(pointer, 0);
            };
            table.log = [](void *user, std::uint32_t, const char *message) {
                static_cast<counting_services *>(user)->messages.emplace_back(message);
            };
        }

        counting_services(const counting_services &) = delete;
        counting_services &operator=(const counting_services &) = delete;
        counting_services(counting_services &&) = delete;
        counting_services &operator=(counting_services &&) = delete;
    };

    [[nodiscard]] core::dynamic_library load_component(const char *path) {
        core::result<core::dynamic_library> loaded = core::dynamic_library::load(path);
        CONJURE_REQUIRE_OK(loaded);
        return std::move(loaded).value();
    }

    [[nodiscard]] conjure_freetype_identity_record identity_of(const core::dynamic_library &library) {
        const conjure_freetype_identity_function identity =
          library.symbol_as<conjure_freetype_identity_function>(CONJURE_FREETYPE_IDENTITY_SYMBOL);
        REQUIRE(identity != nullptr);
        return identity();
    }

    [[nodiscard]] const conjure_freetype_api *create_component(
      const core::dynamic_library &library,
      const counting_services &services,
      const conjure_freetype_identity_record &expected
    ) {
        const conjure_freetype_create_function create =
          library.symbol_as<conjure_freetype_create_function>(CONJURE_FREETYPE_CREATE_SYMBOL);
        REQUIRE(create != nullptr);
        return create(&services.table, &expected);
    }

    [[nodiscard]] conjure_freetype_glyph_request request_of(u32 glyph, f32 sizePx, f32 offsetX = 0.0f) {
        conjure_freetype_glyph_request request = {};
        request.glyph = glyph;
        request.size_px = sizePx;
        request.offset_x = offsetX;
        request.hinting = CONJURE_FREETYPE_HINTING_LIGHT;
        return request;
    }

    // Measures and renders a glyph through the C table; returns the first non-zero code, or 0 with 'pixels' filled.
    [[nodiscard]] std::int32_t rasterise(
      const conjure_freetype_api &api,
      conjure_freetype_face *face,
      const conjure_freetype_glyph_request &request,
      std::vector<u8> &pixels
    ) {
        conjure_freetype_glyph_image image = {};
        const std::int32_t measured = api.measure_glyph(face, &request, &image);
        if (measured != 0) {
            return measured;
        }
        pixels.assign(static_cast<usize>(image.width) * image.height, 0);
        if (pixels.empty()) {
            return 0;
        }
        return api.render_glyph(face, &request, pixels.data(), image.width, pixels.size());
    }

    [[nodiscard]] std::string identity_text(const conjure_freetype_identity_record &identity) {
        return std::format("hash {:016x}", identity.interface_hash);
    }

    // The identity record is the one layout every interface version shares (freetype_component.h): a change to it is a
    // change of the contract, not of the interface version.
    static_assert(sizeof(conjure_freetype_identity_record) == 24);
    static_assert(offsetof(conjure_freetype_identity_record, interface_version) == 0);
    static_assert(offsetof(conjure_freetype_identity_record, freetype_major) == 4);
    static_assert(offsetof(conjure_freetype_identity_record, interface_hash) == 8);
    static_assert(offsetof(conjure_freetype_identity_record, freetype_minor) == 16);
    static_assert(offsetof(conjure_freetype_identity_record, freetype_patch) == 20);

    // FreeType's own API, none of which the component exports.
    constexpr std::array<const char *, 4> FREETYPE_API_SYMBOLS = {
      "FT_Init_FreeType",
      "FT_New_Library",
      "FT_New_Memory_Face",
      "FT_Load_Glyph"
    };

    // xorshift64: the same mutations on every platform and run.
    [[nodiscard]] u64 next_random(u64 &state) noexcept {
        state ^= state << 13u;
        state ^= state >> 7u;
        state ^= state << 17u;
        return state;
    }
}

TEST_SUITE("text/freetype_component") {

    TEST_CASE("text_freetype - the component's identity is the interface, its hash and FreeType 2.15.0, and it exports "
              "none of FreeType") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        const conjure_freetype_identity_record identity = identity_of(library);
        CHECK(identity.interface_version == CONJURE_FREETYPE_INTERFACE_VERSION);
        CHECK(identity.interface_hash == CONJURE_FREETYPE_INTERFACE_HASH);
        CHECK(identity.freetype_major == 2);
        CHECK(identity.freetype_minor == 15);
        CHECK(identity.freetype_patch == 0);

        const core::dynamic_library altered = load_component(CONJURE_TEST_FREETYPE_ALTERED_COMPONENT);
        const conjure_freetype_identity_record alteredIdentity = identity_of(altered);
        CHECK(alteredIdentity.interface_version == identity.interface_version);
        CHECK(alteredIdentity.interface_hash != identity.interface_hash);

        for (const char *symbol : FREETYPE_API_SYMBOLS) {
            CAPTURE(std::string_view(symbol));
            CHECK(library.symbol(symbol) == nullptr);
            CHECK(altered.symbol(symbol) == nullptr);
        }
    }

    TEST_CASE("text_freetype - the component allocates only through the services and frees all of it") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        CHECK(api->struct_size == sizeof(conjure_freetype_api));
        CHECK(api->interface_version == CONJURE_FREETYPE_INTERFACE_VERSION);

        const std::vector<std::byte> inter = engine_font_regular();
        core::result<opentype_font> parsed = opentype_font::parse(std::vector<std::byte>(inter));
        CONJURE_REQUIRE_OK(parsed);

        conjure_freetype_context *context = nullptr;
        const u64 beforeContext = services.allocations;
        REQUIRE(api->create_context(api->instance, &context) == 0);
        CHECK(services.allocations > beforeContext);
        conjure_freetype_face *face = nullptr;
        REQUIRE(api->create_face(context, inter.data(), inter.size(), &face) == 0);

        std::vector<u8> pixels = {};
        for (const char32_t character : std::u32string_view(U"AgWj@")) {
            const conjure_freetype_glyph_request request = request_of(parsed.value().glyph_for(character), 24.0f);
            REQUIRE(rasterise(*api, face, request, pixels) == 0);
            CHECK(std::ranges::any_of(pixels, [](u8 value) { return value != 0; }));
        }
        const conjure_freetype_glyph_request space = request_of(parsed.value().glyph_for(U' '), 24.0f);
        conjure_freetype_glyph_image image = {};
        REQUIRE(api->measure_glyph(face, &space, &image) == 0);
        CHECK(image.width == 0);
        CHECK(image.height == 0);

        api->destroy_face(face);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.allocations > 0);
        CHECK(services.frees == services.allocations);
        CHECK(services.foreignFrees == 0);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - a subpixel shift moves the ink right and the image is the measured size") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        const std::vector<std::byte> inter = engine_font_regular();
        core::result<opentype_font> parsed = opentype_font::parse(std::vector<std::byte>(inter));
        CONJURE_REQUIRE_OK(parsed);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);
        conjure_freetype_face *face = nullptr;
        REQUIRE(api->create_face(context, inter.data(), inter.size(), &face) == 0);

        const u32 glyph = parsed.value().glyph_for(U'l');
        std::vector<u8> unshifted = {};
        std::vector<u8> shifted = {};
        conjure_freetype_glyph_image unshiftedImage = {};
        conjure_freetype_glyph_image shiftedImage = {};
        const conjure_freetype_glyph_request atZero = request_of(glyph, 12.0f, 0.0f);
        const conjure_freetype_glyph_request atHalf = request_of(glyph, 12.0f, 0.5f);
        REQUIRE(api->measure_glyph(face, &atZero, &unshiftedImage) == 0);
        REQUIRE(rasterise(*api, face, atZero, unshifted) == 0);
        REQUIRE(api->measure_glyph(face, &atHalf, &shiftedImage) == 0);
        REQUIRE(rasterise(*api, face, atHalf, shifted) == 0);
        CHECK(unshifted.size() == static_cast<usize>(unshiftedImage.width) * unshiftedImage.height);
        CHECK(shifted != unshifted);

        // The ink's centre of mass moves right by about half a pixel.
        const auto centre = [](const std::vector<u8> &pixels, const conjure_freetype_glyph_image &image) {
            f64 weighted = 0.0;
            f64 total = 0.0;
            for (usize index = 0; index < pixels.size(); ++index) {
                const f64 column = static_cast<f64>(index % image.width) + static_cast<f64>(image.bearing_x);
                weighted += (column + 0.5) * static_cast<f64>(pixels[index]);
                total += static_cast<f64>(pixels[index]);
            }
            return weighted / total;
        };
        const f64 moved = centre(shifted, shiftedImage) - centre(unshifted, unshiftedImage);
        CHECK(moved > 0.3);
        CHECK(moved < 0.7);

        api->destroy_face(face);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - create refuses a caller that expects another identity, logging both, and allocates "
              "nothing") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        conjure_freetype_identity_record expected = identity_of(library);
        expected.interface_hash ^= 1u;
        CHECK(create_component(library, services, expected) == nullptr);
        CHECK(services.allocations == 0);
        REQUIRE(services.messages.size() == 1);
        CHECK(services.messages[0].find(identity_text(identity_of(library))) != std::string::npos);
        CHECK(services.messages[0].find(identity_text(expected)) != std::string::npos);

        expected = identity_of(library);
        expected.freetype_minor = 14;
        CHECK(create_component(library, services, expected) == nullptr);
        CHECK(services.allocations == 0);
        CHECK(services.messages.size() == 2);
    }

    TEST_CASE("text_freetype - the engine installs the component and rasterises through it, counting FreeType's "
              "memory in core::memory") {
        const scoped_freetype_component component = {};
        const std::shared_ptr<detail::glyph_rasteriser> rasteriser = detail::installed_glyph_rasteriser();
        REQUIRE(rasteriser != nullptr);
        const std::vector<std::byte> inter = engine_font_regular();
        core::result<opentype_font> parsed = opentype_font::parse(std::vector<std::byte>(inter));
        CONJURE_REQUIRE_OK(parsed);

        conjure::testing::allocation_scope scope = {};
        core::result<std::unique_ptr<detail::glyph_rasteriser_context>> context = rasteriser->create_context();
        CONJURE_REQUIRE_OK(context);
        core::result<std::unique_ptr<detail::glyph_face>> face = context.value()->create_face(inter);
        CONJURE_REQUIRE_OK(face);
        // FreeType's library and face come from the component's FT_Memory, which the engine routes to its tracked
        // allocation: far more blocks than the adapter's own two objects.
        CHECK(scope.allocation_count() > 10);

        detail::glyph_raster_request request = {};
        request.glyph = parsed.value().glyph_for(U'Q');
        request.sizePx = 32.0f;
        core::result<detail::glyph_image_info> measured = face.value()->measure(request);
        CONJURE_REQUIRE_OK(measured);
        const detail::glyph_image_info image = measured.value();
        CHECK(image.width > 10);
        CHECK(image.height > 20);
        CHECK(image.bearingY > 15);
        std::vector<u8> pixels(static_cast<usize>(image.width) * image.height);
        CONJURE_REQUIRE_OK(face.value()->render(request, pixels));
        CHECK(std::ranges::count(pixels, u8 {255}) > 0);

        std::vector<u8> tooSmall(pixels.size() - 1);
        CONJURE_CHECK_ERROR(face.value()->render(request, tooSmall), core::error_code::INVALID_ARGUMENT);
        request.glyph = static_cast<u16>(parsed.value().glyph_count());
        CONJURE_CHECK_ERROR(face.value()->measure(request), font_error::FONT_FACE_INVALID);

        const std::array<std::byte, 16> junk = {};
        CONJURE_CHECK_ERROR(context.value()->create_face(junk), font_error::FONT_FACE_INVALID);
    }

    TEST_CASE("text_freetype - a component of another interface hash is refused with FONT_RASTERISER_MISMATCH "
              "naming both identities") {
        const scoped_fake_rasteriser fake = {};
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        const core::dynamic_library altered = load_component(CONJURE_TEST_FREETYPE_ALTERED_COMPONENT);
        const std::shared_ptr<detail::glyph_rasteriser> before = detail::installed_glyph_rasteriser();

        const core::result<void> refused = install_freetype_component(altered);
        CONJURE_CHECK_ERROR(refused, font_error::FONT_RASTERISER_MISMATCH);
        REQUIRE_FALSE(refused.has_value());
        const std::string message = refused.get_error().message();
        CHECK(message.find(identity_text(identity_of(altered))) != std::string::npos);
        CHECK(message.find(identity_text(identity_of(library))) != std::string::npos);
        CHECK(message.find("FreeType 2.15.0") != std::string::npos);
        CHECK(detail::installed_glyph_rasteriser() == before);
    }

    TEST_CASE("text_freetype - a distance field is the coverage image and the spread round it, and leaves the face as "
              "it was") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);
        const std::vector<std::byte> font = make_ligature_font();
        conjure_freetype_face *face = nullptr;
        REQUIRE(api->create_face(context, font.data(), font.size(), &face) == 0);

        conjure_freetype_glyph_request coverage = request_of(glyph_id(ligature_glyph::LETTER_A), 33.0f);
        coverage.hinting = CONJURE_FREETYPE_HINTING_NONE;
        conjure_freetype_glyph_image inked = {};
        REQUIRE(api->measure_glyph(face, &coverage, &inked) == 0);
        std::vector<u8> before = {};
        REQUIRE(rasterise(*api, face, coverage, before) == 0);

        conjure_freetype_sdf_request request = {};
        request.glyph = coverage.glyph;
        request.size_px = coverage.size_px;
        for (const std::uint32_t spread : {CONJURE_FREETYPE_MIN_SPREAD_PX, 7u, CONJURE_FREETYPE_MAX_SPREAD_PX}) {
            CAPTURE(spread);
            request.spread_px = spread;
            conjure_freetype_glyph_image image = {};
            REQUIRE(api->measure_sdf(face, &request, &image) == 0);
            CHECK(image.width == inked.width + 2 * spread);
            CHECK(image.height == inked.height + 2 * spread);
            CHECK(image.bearing_x == inked.bearing_x - static_cast<std::int32_t>(spread));
            CHECK(image.bearing_y == inked.bearing_y + static_cast<std::int32_t>(spread));
            std::vector<u8> field(static_cast<usize>(image.width) * image.height, 0);
            REQUIRE(api->render_sdf(face, &request, field.data(), image.width, field.size()) == 0);
            const usize middleRow = static_cast<usize>(image.height) / 2 * image.width;
            CHECK(field.at(middleRow) < 128);
            CHECK(field.at(middleRow + image.width / 2) > 128);
            // The same field again, and the face's coverage unchanged by it.
            std::vector<u8> again(field.size(), 0);
            REQUIRE(api->render_sdf(face, &request, again.data(), image.width, again.size()) == 0);
            CHECK(again == field);
            std::vector<u8> after = {};
            REQUIRE(rasterise(*api, face, coverage, after) == 0);
            CHECK(after == before);
            CHECK(api->render_sdf(face, &request, field.data(), image.width, field.size() - 1) ==
                  CONJURE_FREETYPE_INVALID_ARGUMENT);
        }

        // A glyph without ink has no field, and a request outside its ranges is refused.
        conjure_freetype_glyph_image image = {};
        request.glyph = glyph_id(ligature_glyph::SPACE);
        REQUIRE(api->measure_sdf(face, &request, &image) == 0);
        CHECK(image.width == 0);
        CHECK(image.height == 0);
        request.glyph = coverage.glyph;
        for (const std::uint32_t spread : {0u, 1u, 33u}) {
            request.spread_px = spread;
            CHECK(api->measure_sdf(face, &request, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);
        }
        request.spread_px = 6;
        request.overlaps = 2;
        CHECK(api->measure_sdf(face, &request, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);
        request.overlaps = 0;
        request.size_px = 0.0f;
        CHECK(api->measure_sdf(face, &request, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);

        api->destroy_face(face);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - a font with CFF outlines draws the pixels its TrueType twin draws") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);

        ligature_font_options options = {};
        const std::vector<std::byte> trueType = make_ligature_font(options);
        options.cffOutlines = true;
        const std::vector<std::byte> cff = make_ligature_font(options);
        conjure_freetype_face *trueTypeFace = nullptr;
        conjure_freetype_face *cffFace = nullptr;
        REQUIRE(api->create_face(context, trueType.data(), trueType.size(), &trueTypeFace) == 0);
        REQUIRE(api->create_face(context, cff.data(), cff.size(), &cffFace) == 0);

        // Unhinted at 20 px, where the boxes' edges (hundreds of 1000 units) fall on whole pixels, both kinds of
        // outline are the same shape.
        for (const ligature_glyph drawn : {ligature_glyph::NOTDEF, ligature_glyph::LETTER_A, ligature_glyph::BAD_WIDE,
               ligature_glyph::EQUAL_EQUAL_LIGA, ligature_glyph::MARK, ligature_glyph::SPACE}) {
            CAPTURE(glyph_id(drawn));
            conjure_freetype_glyph_request request = request_of(glyph_id(drawn), 20.0f);
            request.hinting = CONJURE_FREETYPE_HINTING_NONE;
            conjure_freetype_glyph_image expected = {};
            conjure_freetype_glyph_image image = {};
            REQUIRE(api->measure_glyph(trueTypeFace, &request, &expected) == 0);
            REQUIRE(api->measure_glyph(cffFace, &request, &image) == 0);
            CHECK(image.width == expected.width);
            CHECK(image.height == expected.height);
            CHECK(image.bearing_x == expected.bearing_x);
            CHECK(image.bearing_y == expected.bearing_y);
            std::vector<u8> expectedPixels = {};
            std::vector<u8> pixels = {};
            REQUIRE(rasterise(*api, trueTypeFace, request, expectedPixels) == 0);
            REQUIRE(rasterise(*api, cffFace, request, pixels) == 0);
            CHECK(pixels == expectedPixels);
            CHECK(pixels.empty() == (drawn == ligature_glyph::SPACE));
        }

        api->destroy_face(cffFace);
        api->destroy_face(trueTypeFace);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - a CID-keyed font draws each glyph through its own font dictionary, hinted too") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);

        ligature_font_options options = {};
        options.cffOutlines = true;
        const std::vector<std::byte> plain = make_ligature_font(options);
        options.cffCidKeyed = true;
        const std::vector<std::byte> cidKeyed = make_ligature_font(options);
        conjure_freetype_face *plainFace = nullptr;
        conjure_freetype_face *cidFace = nullptr;
        REQUIRE(api->create_face(context, plain.data(), plain.size(), &plainFace) == 0);
        REQUIRE(api->create_face(context, cidKeyed.data(), cidKeyed.size(), &cidFace) == 0);

        // Every glyph, so both halves: the second one's outlines are subroutines the first dictionary does not have.
        for (const std::uint32_t hinting : {CONJURE_FREETYPE_HINTING_LIGHT, CONJURE_FREETYPE_HINTING_NONE}) {
            for (u16 glyph = 0; glyph < glyph_id(ligature_glyph::COUNT); ++glyph) {
                CAPTURE(hinting);
                CAPTURE(glyph);
                conjure_freetype_glyph_request request = request_of(glyph, 23.0f);
                request.hinting = hinting;
                std::vector<u8> expected = {};
                std::vector<u8> pixels = {};
                REQUIRE(rasterise(*api, plainFace, request, expected) == 0);
                REQUIRE(rasterise(*api, cidFace, request, pixels) == 0);
                CHECK(pixels == expected);
                if (glyph == glyph_id(ligature_glyph::LETTER_A)) {
                    CHECK(std::ranges::count(pixels, u8{255}) > 0);
                }
            }
        }

        api->destroy_face(cidFace);
        api->destroy_face(plainFace);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.frees == services.allocations);
    }

    TEST_CASE("text_freetype - the refusal corpus returns FreeType errors and leaks nothing") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);
        const std::vector<std::byte> inter = engine_font_regular();

        conjure_freetype_face *face = nullptr;
        SUBCASE("programs FreeType cannot open") {
            CHECK(api->create_face(context, inter.data(), 0, &face) == 0x02);
            const std::vector<std::byte> junk(4096, std::byte {0x5A});
            CHECK(api->create_face(context, junk.data(), junk.size(), &face) != 0);
            CHECK(api->create_face(context, inter.data(), 100, &face) != 0);
            CHECK(api->create_face(context, nullptr, 16, &face) == CONJURE_FREETYPE_INVALID_ARGUMENT);
            CHECK(api->create_face(nullptr, inter.data(), inter.size(), &face) == CONJURE_FREETYPE_INVALID_ARGUMENT);
            CHECK(face == nullptr);
        }
        SUBCASE("requests outside what a glyph can be") {
            REQUIRE(api->create_face(context, inter.data(), inter.size(), &face) == 0);
            conjure_freetype_glyph_image image = {};
            const f32 sizes[] = {0.0f, -4.0f, std::numeric_limits<f32>::quiet_NaN(),
                                 std::numeric_limits<f32>::infinity(), 1.0e9f};
            for (const f32 size : sizes) {
                const conjure_freetype_glyph_request request = request_of(36, size);
                CHECK(api->measure_glyph(face, &request, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);
            }
            const conjure_freetype_glyph_request pastLast = request_of(65535, 16.0f);
            CHECK(api->measure_glyph(face, &pastLast, &image) == 0x10);
            const std::array<f32, 3> shifts = {-0.25f, 1.0f, 2.0f};
            for (const f32 shift : shifts) {
                const conjure_freetype_glyph_request badShift = request_of(36, 16.0f, shift);
                CHECK(api->measure_glyph(face, &badShift, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);
            }
            conjure_freetype_glyph_request badShift = request_of(36, 16.0f);
            badShift.hinting = 7;
            CHECK(api->measure_glyph(face, &badShift, &image) == CONJURE_FREETYPE_INVALID_ARGUMENT);

            // A buffer smaller than the image, or a pitch narrower than it, is refused before a byte is written.
            const conjure_freetype_glyph_request request = request_of(36, 40.0f);
            REQUIRE(api->measure_glyph(face, &request, &image) == 0);
            REQUIRE(image.width > 1);
            std::vector<u8> pixels(static_cast<usize>(image.width) * image.height, 0xEE);
            CHECK(api->render_glyph(face, &request, pixels.data(), image.width, pixels.size() - 1) ==
                  CONJURE_FREETYPE_INVALID_ARGUMENT);
            CHECK(api->render_glyph(face, &request, pixels.data(), image.width - 1, pixels.size()) ==
                  CONJURE_FREETYPE_INVALID_ARGUMENT);
            CHECK(std::ranges::all_of(pixels, [](u8 value) { return value == 0xEE; }));
            CHECK(api->render_glyph(face, &request, nullptr, image.width, pixels.size()) ==
                  CONJURE_FREETYPE_INVALID_ARGUMENT);
            CHECK(api->render_glyph(face, &request, pixels.data(), image.width, pixels.size()) == 0);
            api->destroy_face(face);
        }
        SUBCASE("outlines too large for a distance field") {
            ligature_font_options options = {};
            options.stressGlyphs = true;
            const std::vector<std::byte> font = make_ligature_font(options);
            REQUIRE(api->create_face(context, font.data(), font.size(), &face) == 0);
            conjure_freetype_sdf_request request = {};
            request.size_px = 48.0f;
            request.spread_px = 6;
            conjure_freetype_glyph_image image = {};
            std::vector<u8> pixels = {};
            const auto render = [&](stress_glyph glyph, std::uint32_t overlaps) {
                request.glyph = stress_glyph_id(options, glyph);
                request.overlaps = overlaps;
                REQUIRE(api->measure_sdf(face, &request, &image) == 0);
                pixels.assign(static_cast<usize>(image.width) * image.height, 0);
                return api->render_sdf(face, &request, pixels.data(), image.width, pixels.size());
            };

            // The zigzag's field takes some 160 million distances, and an image for each of 4,000 contours over two
            // gigabytes. Neither is begun. What does draw at this size takes seconds: the [slow] case below.
            CHECK(render(stress_glyph::ZIGZAG, 0) == CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX);
            CHECK(image.width > 700);
            CHECK(image.width < 768);
            CHECK(render(stress_glyph::ZIGZAG, 1) == CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX);
            const u64 before = services.bytesAllocated;
            CHECK(render(stress_glyph::BOXES, 1) == CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX);
            CHECK(services.bytesAllocated - before < u64{16} * 1024 * 1024);

            // What the images take is measured with them: a field that is refused adds nothing to its coverage, and
            // one that is made counts more than its pixels.
            conjure_freetype_glyph_request plain =
              request_of(stress_glyph_id(options, stress_glyph::ZIGZAG), 48.0f);
            plain.hinting = CONJURE_FREETYPE_HINTING_NONE;
            conjure_freetype_glyph_image inked = {};
            REQUIRE(api->measure_glyph(face, &plain, &inked) == 0);
            // 14,000 lines cross 700 rows each, and every crossing is searched for in a row 700 pixels wide.
            CHECK(inked.work > u64{14000} * 700 * 10);
            request.glyph = plain.glyph;
            request.overlaps = 0;
            REQUIRE(api->measure_sdf(face, &request, &image) == 0);
            CHECK(image.work == inked.work);
            plain.glyph = stress_glyph_id(options, stress_glyph::BOXES);
            request.glyph = plain.glyph;
            REQUIRE(api->measure_glyph(face, &plain, &inked) == 0);
            REQUIRE(api->measure_sdf(face, &request, &image) == 0);
            CHECK(image.work > inked.work + static_cast<u64>(image.width) * image.height);
            CHECK(image.work < inked.work + 134217728);

            // The coverage of the same outline still draws, and a small field of as many contours is made.
            // At 4 and 6 px light hinting stretches its 15 em past the 16 a glyph may have.
            const conjure_freetype_glyph_request coverage =
              request_of(stress_glyph_id(options, stress_glyph::ZIGZAG), 5.0f);
            CHECK(rasterise(*api, face, coverage, pixels) == 0);
            request.size_px = 2.0f;
            CHECK(render(stress_glyph::BOXES, 1) == 0);
            api->destroy_face(face);
        }

        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.frees == services.allocations);
        CHECK(services.foreignFrees == 0);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - the largest outlines of the refusal corpus draw what is not refused: the coverage of "
              "14,000 lines and the field of 4,000 contours [slow]") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);
        ligature_font_options options = {};
        options.stressGlyphs = true;
        const std::vector<std::byte> font = make_ligature_font(options);
        conjure_freetype_face *face = nullptr;
        REQUIRE(api->create_face(context, font.data(), font.size(), &face) == 0);

        const conjure_freetype_glyph_request coverage =
          request_of(stress_glyph_id(options, stress_glyph::ZIGZAG), 48.0f);
        std::vector<u8> pixels = {};
        CHECK(rasterise(*api, face, coverage, pixels) == 0);
        CHECK(std::ranges::any_of(pixels, [](u8 value) { return value > 0; }));

        conjure_freetype_sdf_request request = {};
        request.glyph = stress_glyph_id(options, stress_glyph::BOXES);
        request.size_px = 48.0f;
        request.spread_px = 6;
        conjure_freetype_glyph_image image = {};
        REQUIRE(api->measure_sdf(face, &request, &image) == 0);
        pixels.assign(static_cast<usize>(image.width) * image.height, 0);
        CHECK(api->render_sdf(face, &request, pixels.data(), image.width, pixels.size()) == 0);
        CHECK(std::ranges::any_of(pixels, [](u8 value) { return value > 128; }));
        const u64 before = services.bytesAllocated;
        request.overlaps = 1;
        CHECK(
          api->render_sdf(face, &request, pixels.data(), image.width, pixels.size()) ==
          CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX
        );
        CHECK(services.bytesAllocated - before < u64{16} * 1024 * 1024);

        api->destroy_face(face);
        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.frees == services.allocations);
        CHECK(services.foreignFrees == 0);
        CHECK(services.live.empty());
    }

    TEST_CASE("text_freetype - 10,000 mutated copies of a font open, rasterise or are refused, and leak nothing "
              "[slow]") {
        const core::dynamic_library library = load_component(CONJURE_TEST_FREETYPE_COMPONENT);
        counting_services services = {};
        const conjure_freetype_api *api = create_component(library, services, identity_of(library));
        REQUIRE(api != nullptr);
        conjure_freetype_context *context = nullptr;
        REQUIRE(api->create_context(api->instance, &context) == 0);

        std::vector<std::byte> original = {};
        SUBCASE("TrueType outlines") {
            original = make_ligature_font();
        }
        SUBCASE("CFF outlines") {
            ligature_font_options options = {};
            options.cffOutlines = true;
            original = make_ligature_font(options);
        }
        SUBCASE("CID-keyed CFF outlines") {
            ligature_font_options options = {};
            options.cffOutlines = true;
            options.cffCidKeyed = true;
            original = make_ligature_font(options);
        }
        std::vector<std::byte> mutated = original;
        std::vector<u8> pixels = {};
        u64 state = 0x9E3779B97F4A7C15ull;
        u32 opened = 0;
        u32 rendered = 0;
        u32 fields = 0;
        for (u32 copy = 0; copy < 10000; ++copy) {
            std::ranges::copy(original, mutated.begin());
            const u64 changes = 1 + next_random(state) % 8;
            for (u64 change = 0; change < changes; ++change) {
                const usize at = static_cast<usize>(next_random(state) % mutated.size());
                mutated[at] = static_cast<std::byte>(next_random(state));
            }

            conjure_freetype_face *face = nullptr;
            if (api->create_face(context, mutated.data(), mutated.size(), &face) != 0) {
                continue;
            }
            ++opened;
            for (u32 glyph = 0; glyph < 6; ++glyph) {
                const conjure_freetype_glyph_request request = request_of(glyph, 9.0f + static_cast<f32>(glyph * 7));
                conjure_freetype_glyph_image image = {};
                if (api->measure_glyph(face, &request, &image) != 0) {
                    continue;
                }
                // A mutated outline may claim any size; the glyph pool refuses one larger than a page the same way.
                if (image.width > 1024 || image.height > 1024) {
                    continue;
                }
                if (rasterise(*api, face, request, pixels) == 0 && !pixels.empty()) {
                    ++rendered;
                }
                conjure_freetype_sdf_request field = {};
                field.glyph = glyph;
                field.size_px = request.size_px;
                field.spread_px = 2;
                field.overlaps = glyph % 2;
                if (api->measure_sdf(face, &field, &image) != 0 || image.width > 256 || image.height > 256) {
                    continue;
                }
                pixels.assign(static_cast<usize>(image.width) * image.height, 0);
                if (!pixels.empty() &&
                    api->render_sdf(face, &field, pixels.data(), image.width, pixels.size()) == 0) {
                    ++fields;
                }
            }
            api->destroy_face(face);
        }
        MESSAGE(
          "opened " << opened << " of 10000 mutated copies, rendered " << rendered << " glyphs and " << fields
                    << " distance fields"
        );
        CHECK(opened > 0);
        CHECK(rendered > 0);
        CHECK(fields > 0);

        api->destroy_context(context);
        api->destroy_instance(api->instance);
        CHECK(services.frees == services.allocations);
        CHECK(services.foreignFrees == 0);
        CHECK(services.live.empty());
    }
}
