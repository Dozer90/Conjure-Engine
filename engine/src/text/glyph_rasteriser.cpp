#include "glyph_rasteriser.h"

#include "freetype_component_hash.h"
#include "text/freetype/freetype_component.h"

#include "conjure/text/font_document.h"
#include "conjure/text/log_category.h"
#include "conjure/text/register.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/memory/tracked_allocation.h"

#include <array>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

// The process's rasteriser installation point (glyph_rasteriser.h), the component's install and uninstall
// (register.h), and the adapter from the component's C table to detail::glyph_rasteriser (docs/design/19_ui_system.md
// 12.1.15). The adapter lends the component the engine's tracked allocation, so every byte FreeType allocates is
// counted by core::memory, and turns the component's FreeType error codes into errors the glyph pool caches as
// refusals.

namespace conjure::text {

    namespace {

        // The two C entry points the conjure_freetype component exports (docs/design/19_ui_system.md 12.1.15).
        constexpr std::array<const char *, 2> GLYPH_RASTERISER_COMPONENT_ENTRY_POINTS = {
          CONJURE_FREETYPE_IDENTITY_SYMBOL,
          CONJURE_FREETYPE_CREATE_SYMBOL
        };

        // The identity of the component this build of the engine was built with.
        [[nodiscard]] conjure_freetype_identity_record engine_component_identity() noexcept {
            conjure_freetype_identity_record identity = {};
            identity.interface_version = CONJURE_FREETYPE_INTERFACE_VERSION;
            identity.interface_hash = CONJURE_FREETYPE_INTERFACE_HASH;
            identity.freetype_major = CONJURE_FREETYPE_VERSION_MAJOR;
            identity.freetype_minor = CONJURE_FREETYPE_VERSION_MINOR;
            identity.freetype_patch = CONJURE_FREETYPE_VERSION_PATCH;
            return identity;
        }

        [[nodiscard]] std::string describe_identity(const conjure_freetype_identity_record &identity) {
            return std::format(
              "interface {} (hash {:016x}, FreeType {}.{}.{})",
              identity.interface_version,
              identity.interface_hash,
              identity.freetype_major,
              identity.freetype_minor,
              identity.freetype_patch
            );
        }

        [[nodiscard]] bool same_identity(
          const conjure_freetype_identity_record &left,
          const conjure_freetype_identity_record &right
        ) noexcept {
            return left.interface_version == right.interface_version && left.interface_hash == right.interface_hash &&
              left.freetype_major == right.freetype_major && left.freetype_minor == right.freetype_minor &&
              left.freetype_patch == right.freetype_patch;
        }

        /*-------------------------------------------------------------------*/
        // The services the engine lends the component

        void *component_allocate(void *, std::size_t size, std::size_t alignment) noexcept {
            return core::memory::tracked_allocate(size, alignment);
        }

        void component_free(void *, void *pointer) noexcept {
            core::memory::tracked_free(pointer, 0);
        }

        void component_log(void *, std::uint32_t level, const char *message) noexcept {
            const std::string_view text = message != nullptr ? std::string_view(message) : std::string_view();
            if (level == CONJURE_FREETYPE_LOG_ERROR) {
                CONJURE_LOG_ERROR(LOG_TEXT, "{}", text);
            } else if (level == CONJURE_FREETYPE_LOG_WARNING) {
                CONJURE_LOG_WARN(LOG_TEXT, "{}", text);
            } else {
                CONJURE_LOG_INFO(LOG_TEXT, "{}", text);
            }
        }

        // Static storage: the component keeps a copy, and the functions hold no state.
        constexpr conjure_freetype_services COMPONENT_SERVICES = {
          nullptr,
          component_allocate,
          component_free,
          component_log
        };

        /*-------------------------------------------------------------------*/
        // The adapter

        [[nodiscard]] conjure_freetype_glyph_request component_request(const detail::glyph_raster_request &request) {
            conjure_freetype_glyph_request converted = {};
            converted.glyph = request.glyph;
            converted.size_px = request.sizePx;
            converted.offset_x = request.offsetX;
            converted.hinting = request.hinting == font_hinting::NONE ? CONJURE_FREETYPE_HINTING_NONE
                                                                      : CONJURE_FREETYPE_HINTING_LIGHT;
            return converted;
        }

        [[nodiscard]] conjure_freetype_sdf_request component_request(const detail::glyph_sdf_request &request) {
            conjure_freetype_sdf_request converted = {};
            converted.glyph = request.glyph;
            converted.size_px = request.emPx;
            converted.spread_px = request.spreadPx;
            converted.overlaps = request.joinContours ? 1u : 0u;
            return converted;
        }

        [[nodiscard]] core::error glyph_refusal(u16 glyph, f32 sizePx, std::int32_t code) {
            if (code == CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX) {
                return core::make_error(
                  font_error::FONT_FACE_INVALID,
                  "glyph {} at {} px is more than 16 em wide or high, and FreeType draws none that large",
                  glyph,
                  sizePx
                );
            }
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "FreeType cannot rasterise glyph {} at {} px (FreeType error 0x{:02x})",
              glyph,
              sizePx,
              code
            );
        }

        // render_sdf() has measured the glyph, so it is not too large.
        [[nodiscard]] core::error field_refusal(const detail::glyph_sdf_request &request, std::int32_t code) {
            if (code != CONJURE_FREETYPE_OUTLINE_TOO_COMPLEX) {
                return glyph_refusal(request.glyph, request.emPx, code);
            }
            return core::make_error(
              font_error::FONT_FACE_INVALID,
              "glyph {} has too many points or contours for a distance field at {} px; RASTER and DYNAMIC draw it",
              request.glyph,
              request.emPx
            );
        }

        // An image as the engine keeps it, its fields 16 bits: a glyph beyond them fits no page and no text.
        [[nodiscard]] core::result<detail::glyph_image_info> component_image(
          const conjure_freetype_glyph_image &image,
          u16 glyph,
          f32 sizePx
        ) {
            if (image.width > 0xFFFFu || image.height > 0xFFFFu || image.bearing_x < -0x8000 ||
                image.bearing_x > 0x7FFF || image.bearing_y < -0x8000 || image.bearing_y > 0x7FFF) {
                return core::make_error(
                  font_error::FONT_FACE_INVALID,
                  "glyph {} at {} px has a {}x{} image at ({}, {}), outside what a glyph image holds",
                  glyph,
                  sizePx,
                  image.width,
                  image.height,
                  image.bearing_x,
                  image.bearing_y
                );
            }
            detail::glyph_image_info info = {};
            info.width = static_cast<u16>(image.width);
            info.height = static_cast<u16>(image.height);
            info.bearingX = static_cast<i16>(image.bearing_x);
            info.bearingY = static_cast<i16>(image.bearing_y);
            info.work = image.work;
            return info;
        }

        // INVALID_ARGUMENT for a buffer that is not the image's size.
        [[nodiscard]] core::result<void> component_buffer_fits(
          const conjure_freetype_glyph_image &image,
          usize byteCount,
          u16 glyph,
          f32 sizePx
        ) {
            if (static_cast<usize>(image.width) * image.height == byteCount) {
                return {};
            }
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "glyph {} at {} px needs {}x{} pixels, and the buffer holds {} bytes",
              glyph,
              sizePx,
              image.width,
              image.height,
              byteCount
            );
        }

        class component_face final : public detail::glyph_face {
            public:
                component_face(const conjure_freetype_api &api, conjure_freetype_face *face) noexcept
                  : mApi(api), mFace(face) {}

                ~component_face() override {
                    mApi.destroy_face(mFace);
                }

                component_face(const component_face &) = delete;
                component_face &operator=(const component_face &) = delete;
                component_face(component_face &&) = delete;
                component_face &operator=(component_face &&) = delete;

            public:
                [[nodiscard]] core::result<detail::glyph_image_info> measure(
                  const detail::glyph_raster_request &request
                ) override {
                    const conjure_freetype_glyph_request converted = component_request(request);
                    conjure_freetype_glyph_image image = {};
                    const std::int32_t code = mApi.measure_glyph(mFace, &converted, &image);
                    if (code != 0) {
                        return glyph_refusal(request.glyph, request.sizePx, code);
                    }
                    return component_image(image, request.glyph, request.sizePx);
                }

                [[nodiscard]] core::result<void> render(
                  const detail::glyph_raster_request &request,
                  std::span<u8> pixels
                ) override {
                    const conjure_freetype_glyph_request converted = component_request(request);
                    conjure_freetype_glyph_image image = {};
                    const std::int32_t measured = mApi.measure_glyph(mFace, &converted, &image);
                    if (measured != 0) {
                        return glyph_refusal(request.glyph, request.sizePx, measured);
                    }
                    CONJURE_TRY(component_buffer_fits(image, pixels.size(), request.glyph, request.sizePx));
                    if (pixels.empty()) {
                        return {};
                    }
                    const std::int32_t code =
                      mApi.render_glyph(mFace, &converted, pixels.data(), image.width, pixels.size());
                    if (code != 0) {
                        return glyph_refusal(request.glyph, request.sizePx, code);
                    }
                    return {};
                }

                [[nodiscard]] core::result<detail::glyph_image_info> measure_sdf(
                  const detail::glyph_sdf_request &request
                ) override {
                    const conjure_freetype_sdf_request converted = component_request(request);
                    conjure_freetype_glyph_image image = {};
                    const std::int32_t code = mApi.measure_sdf(mFace, &converted, &image);
                    if (code != 0) {
                        return glyph_refusal(request.glyph, request.emPx, code);
                    }
                    return component_image(image, request.glyph, request.emPx);
                }

                [[nodiscard]] core::result<void> render_sdf(
                  const detail::glyph_sdf_request &request,
                  std::span<u8> pixels
                ) override {
                    const conjure_freetype_sdf_request converted = component_request(request);
                    conjure_freetype_glyph_image image = {};
                    const std::int32_t measured = mApi.measure_sdf(mFace, &converted, &image);
                    if (measured != 0) {
                        return glyph_refusal(request.glyph, request.emPx, measured);
                    }
                    CONJURE_TRY(component_buffer_fits(image, pixels.size(), request.glyph, request.emPx));
                    if (pixels.empty()) {
                        return {};
                    }
                    const std::int32_t code =
                      mApi.render_sdf(mFace, &converted, pixels.data(), image.width, pixels.size());
                    if (code != 0) {
                        return field_refusal(request, code);
                    }
                    return {};
                }

            private:
                const conjure_freetype_api &mApi;
                conjure_freetype_face *mFace = nullptr;
        };

        class component_rasteriser;

        class component_context final : public detail::glyph_rasteriser_context {
            public:
                component_context(
                  std::shared_ptr<const component_rasteriser> owner,
                  const conjure_freetype_api &api,
                  conjure_freetype_context *context
                ) noexcept
                  : mOwner(std::move(owner)), mApi(api), mContext(context) {}

                ~component_context() override {
                    mApi.destroy_context(mContext);
                }

                component_context(const component_context &) = delete;
                component_context &operator=(const component_context &) = delete;
                component_context(component_context &&) = delete;
                component_context &operator=(component_context &&) = delete;

            public:
                [[nodiscard]] core::result<std::unique_ptr<detail::glyph_face>> create_face(
                  std::span<const std::byte> program
                ) override {
                    conjure_freetype_face *face = nullptr;
                    const std::int32_t code = mApi.create_face(mContext, program.data(), program.size(), &face);
                    if (code != 0) {
                        return core::make_error(
                          font_error::FONT_FACE_INVALID,
                          "FreeType cannot read the font program of {} bytes (FreeType error 0x{:02x})",
                          program.size(),
                          code
                        );
                    }
                    return std::unique_ptr<detail::glyph_face>(std::make_unique<component_face>(mApi, face));
                }

            private:
                // Keeps the component's instance alive while a context of it exists.
                std::shared_ptr<const component_rasteriser> mOwner = {};
                const conjure_freetype_api &mApi;
                conjure_freetype_context *mContext = nullptr;
        };

        class component_rasteriser final : public detail::glyph_rasteriser,
                                           public std::enable_shared_from_this<component_rasteriser> {
            public:
                explicit component_rasteriser(const conjure_freetype_api &api) noexcept : mApi(api) {}

                ~component_rasteriser() override {
                    mApi.destroy_instance(mApi.instance);
                }

                component_rasteriser(const component_rasteriser &) = delete;
                component_rasteriser &operator=(const component_rasteriser &) = delete;
                component_rasteriser(component_rasteriser &&) = delete;
                component_rasteriser &operator=(component_rasteriser &&) = delete;

            public:
                [[nodiscard]] core::result<std::unique_ptr<detail::glyph_rasteriser_context>>
                create_context() override {
                    conjure_freetype_context *context = nullptr;
                    const std::int32_t code = mApi.create_context(mApi.instance, &context);
                    if (code != 0) {
                        return core::make_error(
                          core::error_code::BACKEND_FAILURE,
                          "conjure_freetype cannot create a rasteriser context (FreeType error 0x{:02x})",
                          code
                        );
                    }
                    return std::unique_ptr<detail::glyph_rasteriser_context>(
                      std::make_unique<component_context>(shared_from_this(), mApi, context)
                    );
                }

            private:
                const conjure_freetype_api &mApi;
        };

        struct glyph_rasteriser_installation {
            std::mutex mutex = {};
            std::shared_ptr<detail::glyph_rasteriser> rasteriser = {};
        };

        // A function-local static, so the installation exists before any caller and outlives every glyph pool.
        [[nodiscard]] glyph_rasteriser_installation &glyph_rasteriser_installed() noexcept {
            static glyph_rasteriser_installation sInstallation = {};
            return sInstallation;
        }

        [[nodiscard]] std::string glyph_rasteriser_file_name(const core::dynamic_library &library) {
            const std::u8string name = library.path().filename().generic_u8string();
            std::string text = {};
            text.reserve(name.size());
            for (const char8_t character : name) {
                text.push_back(static_cast<char>(character));
            }
            return text;
        }
    }

    namespace detail {

        glyph_face::~glyph_face() = default;

        glyph_rasteriser_context::~glyph_rasteriser_context() = default;

        glyph_rasteriser::~glyph_rasteriser() = default;

        void install_glyph_rasteriser(std::shared_ptr<glyph_rasteriser> rasteriser) noexcept {
            glyph_rasteriser_installation &installation = glyph_rasteriser_installed();
            std::shared_ptr<glyph_rasteriser> previous = {};
            {
                const std::lock_guard<std::mutex> lock(installation.mutex);
                previous = std::exchange(installation.rasteriser, std::move(rasteriser));
            }
            // The previous rasteriser is released outside the lock: its destructor may run component code.
        }

        std::shared_ptr<glyph_rasteriser> installed_glyph_rasteriser() noexcept {
            glyph_rasteriser_installation &installation = glyph_rasteriser_installed();
            const std::lock_guard<std::mutex> lock(installation.mutex);
            return installation.rasteriser;
        }
    }

    core::result<void> install_freetype_component(const core::dynamic_library &library) {
        if (!library.is_loaded()) {
            return core::error(core::error_code::INVALID_ARGUMENT, "no rasteriser component library is loaded");
        }

        const std::string fileName = glyph_rasteriser_file_name(library);
        for (const char *entryPoint : GLYPH_RASTERISER_COMPONENT_ENTRY_POINTS) {
            if (library.symbol(entryPoint) == nullptr) {
                return core::make_error(
                  font_error::FONT_RASTERISER_MISMATCH,
                  "{} is not a conjure_freetype component: it exports no {}",
                  fileName,
                  std::string_view(entryPoint)
                );
            }
        }

        const conjure_freetype_identity_function identityOf =
          library.symbol_as<conjure_freetype_identity_function>(CONJURE_FREETYPE_IDENTITY_SYMBOL);
        const conjure_freetype_create_function create =
          library.symbol_as<conjure_freetype_create_function>(CONJURE_FREETYPE_CREATE_SYMBOL);
        const conjure_freetype_identity_record expected = engine_component_identity();
        const conjure_freetype_identity_record found = identityOf();
        if (!same_identity(found, expected)) {
            return core::make_error(
              font_error::FONT_RASTERISER_MISMATCH,
              "{} is a conjure_freetype component of another build: it is {}, and this engine expects {}",
              fileName,
              describe_identity(found),
              describe_identity(expected)
            );
        }

        // The identities matched, so a component that does not start is out of memory.
        const conjure_freetype_api *api = create(&COMPONENT_SERVICES, &expected);
        if (api == nullptr) {
            return core::make_error(
              core::error_code::OUT_OF_MEMORY,
              "{} could not start (its reason is logged above)",
              fileName
            );
        }
        detail::install_glyph_rasteriser(std::make_shared<component_rasteriser>(*api));
        return {};
    }

    void uninstall_glyph_rasteriser() noexcept {
        detail::install_glyph_rasteriser(nullptr);
    }
}
