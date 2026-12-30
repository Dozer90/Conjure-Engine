#include "ui_assets.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <cstring>
#include <utility>

// The loaders (ui_assets.h). Neither type has a fallback: an instance of a document that failed to load is not
// created, and its failure names the document.

namespace conjure::ui::detail {

    namespace {

        constexpr usize LOADER_REGISTRY_MIN_ENTRY_BYTES = 4 + 16 + 1;

        class loader_registry_reader {
            private:
                std::span<const std::byte> mBytes = {};
                usize mOffset = 0;
                bool mFailed = false;

            public:
                explicit loader_registry_reader(std::span<const std::byte> bytes) noexcept :
                    mBytes(bytes) {}

            public:
                [[nodiscard]] bool failed() const noexcept {
                    return mFailed;
                }

                [[nodiscard]] usize remaining() const noexcept {
                    return mBytes.size() - mOffset;
                }

                [[nodiscard]] u8 read_u8() noexcept {
                    if (mFailed || mOffset >= mBytes.size()) {
                        mFailed = true;
                        return 0;
                    }
                    return static_cast<u8>(mBytes[mOffset++]);
                }

                [[nodiscard]] u32 read_u32() noexcept {
                    u32 value = 0;
                    for (u32 shift = 0; shift < 32; shift += 8) {
                        value |= static_cast<u32>(read_u8()) << shift;
                    }
                    return value;
                }

                [[nodiscard]] u64 read_u64() noexcept {
                    const u64 low = read_u32();
                    const u64 high = read_u32();
                    return low | (high << 32);
                }

                [[nodiscard]] std::string read_string(u32 size) {
                    if (mFailed || size > remaining()) {
                        mFailed = true;
                        return {};
                    }
                    std::string text(size, '\0');
                    std::memcpy(text.data(), mBytes.data() + mOffset, size);
                    mOffset += size;
                    return text;
                }
        };
    }

    core::result<registry_asset> decode_registry(std::span<const std::byte> payload) {
        loader_registry_reader reader(payload);
        const u32 magic = reader.read_u32();
        const u32 version = reader.read_u32();
        if (magic != UI_REGISTRY_COOKED_MAGIC ||
          (version != UI_REGISTRY_COOKED_VERSION && version != UI_REGISTRY_WITH_START)) {
            return core::make_error(ui_error::DOCUMENT_INVALID, "the payload is not a cooked UI registry");
        }
        const u32 count = reader.read_u32();
        if (static_cast<usize>(count) * LOADER_REGISTRY_MIN_ENTRY_BYTES > reader.remaining()) {
            return core::make_error(ui_error::DOCUMENT_INVALID, "the cooked UI registry is damaged: cook it again");
        }
        registry_asset registry = {};
        registry.instances.reserve(count);
        for (u32 index = 0; index < count && !reader.failed(); ++index) {
            registry_instance instance = {};
            instance.name = reader.read_string(reader.read_u32());
            const u64 high = reader.read_u64();
            const u64 low = reader.read_u64();
            instance.document = assets::asset_id(high, low);
            const u8 create = reader.read_u8();
            if (create != static_cast<u8>(registry_create::STARTUP) || !is_registration_name(instance.name)) {
                return core::make_error(ui_error::DOCUMENT_INVALID, "the cooked UI registry is damaged: cook it again");
            }
            instance.create = registry_create::STARTUP;
            registry.instances.push_back(std::move(instance));
        }
        if (version == UI_REGISTRY_WITH_START) {
            registry.startScreen = reader.read_string(reader.read_u32());
        }
        if (reader.failed() || reader.remaining() != 0 ||
          (version == UI_REGISTRY_WITH_START && registry.startScreen.empty())) {
            return core::make_error(ui_error::DOCUMENT_INVALID, "the cooked UI registry is damaged: cook it again");
        }
        return registry;
    }

    core::result<ui_document> ui_document_loader::load_cpu_typed(
      const assets::load_context &context,
      std::span<const std::byte> payloadBytes
    ) const {
        return ui_document::from_payload(context.id, payloadBytes);
    }

    core::result<ui_document> ui_document_loader::finalise_typed(
      const assets::finalise_context &,
      ui_document &&intermediate
    ) const {
        return std::move(intermediate);
    }

    std::optional<ui_document> ui_document_loader::create_fallback_typed() const {
        return std::nullopt;
    }

    core::result<registry_asset> ui_registry_loader::load_cpu_typed(
      const assets::load_context &,
      std::span<const std::byte> payloadBytes
    ) const {
        return decode_registry(payloadBytes);
    }

    core::result<registry_asset> ui_registry_loader::finalise_typed(
      const assets::finalise_context &,
      registry_asset &&intermediate
    ) const {
        return std::move(intermediate);
    }

    std::optional<registry_asset> ui_registry_loader::create_fallback_typed() const {
        return std::nullopt;
    }
}
