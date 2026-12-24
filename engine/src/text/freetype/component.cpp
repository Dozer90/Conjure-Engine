#include "freetype_component.h"
#include "freetype_component_hash.h"
#include "ft_rasteriser.h"

#include <ft2build.h>
#include <freetype/freetype.h>

#include <cinttypes>
#include <cstdio>
#include <new>

// The component's two exported entry points (freetype_component.h, docs/design/19_ui_system.md 12.1.15): its
// identity, and the instance that owns the services and the function table.

static_assert(FREETYPE_MAJOR == CONJURE_FREETYPE_VERSION_MAJOR && FREETYPE_MINOR == CONJURE_FREETYPE_VERSION_MINOR &&
                FREETYPE_PATCH == CONJURE_FREETYPE_VERSION_PATCH,
              "the FreeType headers are not the version the build read from the pinned sources");

struct conjure_freetype_instance {
    conjure_freetype_services services = {};
    conjure_freetype_api api = {};
};

namespace conjure::text::detail {

    namespace {

        [[nodiscard]] conjure_freetype_identity_record component_identity() noexcept {
            conjure_freetype_identity_record identity = {};
            identity.interface_version = CONJURE_FREETYPE_INTERFACE_VERSION;
            identity.interface_hash = CONJURE_FREETYPE_INTERFACE_HASH;
            identity.freetype_major = FREETYPE_MAJOR;
            identity.freetype_minor = FREETYPE_MINOR;
            identity.freetype_patch = FREETYPE_PATCH;
            return identity;
        }

        [[nodiscard]] bool same_identity(
          const conjure_freetype_identity_record &left,
          const conjure_freetype_identity_record &right
        ) noexcept {
            return left.interface_version == right.interface_version && left.interface_hash == right.interface_hash &&
              left.freetype_major == right.freetype_major && left.freetype_minor == right.freetype_minor &&
              left.freetype_patch == right.freetype_patch;
        }

        void destroy_instance(conjure_freetype_instance *instance) noexcept {
            if (instance == nullptr) {
                return;
            }
            const conjure_freetype_services services = instance->services;
            instance->~conjure_freetype_instance();
            services.free(services.user_data, instance);
        }

        std::int32_t create_context(conjure_freetype_instance *instance, conjure_freetype_context **context) noexcept {
            if (instance == nullptr) {
                return CONJURE_FREETYPE_INVALID_ARGUMENT;
            }
            return ft_create_context(&instance->services, context);
        }
    }
}

CONJURE_FREETYPE_API conjure_freetype_identity_record conjure_freetype_identity() {
    return conjure::text::detail::component_identity();
}

CONJURE_FREETYPE_API const conjure_freetype_api *conjure_freetype_create(
  const conjure_freetype_services *services,
  const conjure_freetype_identity_record *expected
) {
    using namespace conjure::text::detail;

    if (services == nullptr || services->allocate == nullptr || services->free == nullptr || services->log == nullptr) {
        return nullptr;
    }
    const conjure_freetype_identity_record own = component_identity();
    if (expected == nullptr || !same_identity(own, *expected)) {
        // A stack buffer and snprintf: the refusal allocates nothing.
        char message[256] = {};
        if (expected == nullptr) {
            std::snprintf(message, sizeof(message), "conjure_freetype: no expected identity was given");
        } else {
            std::snprintf(
              message,
              sizeof(message),
              "conjure_freetype: this library is interface %" PRIu32 " (hash %016" PRIx64 ", FreeType %" PRIu32
              ".%" PRIu32 ".%" PRIu32 "), the caller expects interface %" PRIu32 " (hash %016" PRIx64
              ", FreeType %" PRIu32 ".%" PRIu32 ".%" PRIu32 ")",
              own.interface_version,
              own.interface_hash,
              own.freetype_major,
              own.freetype_minor,
              own.freetype_patch,
              expected->interface_version,
              expected->interface_hash,
              expected->freetype_major,
              expected->freetype_minor,
              expected->freetype_patch
            );
        }
        services->log(services->user_data, CONJURE_FREETYPE_LOG_ERROR, message);
        return nullptr;
    }

    void *storage =
      services->allocate(services->user_data, sizeof(conjure_freetype_instance), alignof(conjure_freetype_instance));
    if (storage == nullptr) {
        services->log(services->user_data, CONJURE_FREETYPE_LOG_ERROR, "conjure_freetype: out of memory");
        return nullptr;
    }
    conjure_freetype_instance *instance = new (storage) conjure_freetype_instance();
    instance->services = *services;
    conjure_freetype_api &api = instance->api;
    api.struct_size = static_cast<std::uint32_t>(sizeof(conjure_freetype_api));
    api.interface_version = CONJURE_FREETYPE_INTERFACE_VERSION;
    api.instance = instance;
    api.destroy_instance = destroy_instance;
    api.create_context = create_context;
    api.destroy_context = ft_destroy_context;
    api.create_face = ft_create_face;
    api.destroy_face = ft_destroy_face;
    api.measure_glyph = ft_measure_glyph;
    api.render_glyph = ft_render_glyph;
    api.measure_sdf = ft_measure_sdf;
    api.render_sdf = ft_render_sdf;
    return &instance->api;
}
