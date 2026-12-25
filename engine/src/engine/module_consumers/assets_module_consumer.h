#pragma once

#include "engine/module_consumers/module_content_file_system.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_registration_set.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// The assets module consumer (docs/design/07_modules.md 9 "Needs from assets", R24, R37): instantiates the
// importer and asset-type factories a module registered (assets::importer_extension_desc /
// asset_type_extension_desc), mounts the manifest's content directory as modules://<name>/, shows it to the
// asset database under the same name and undoes all of it on detach. Asset residency is the manager's, and a
// type's loader and payload deleters are code of the module (code sweep A14-2, L-conc-1): the consumer vetoes an
// unload or a reload while an asset of one of the module's types is loaded or in flight. A type or
// importer that still cannot be unregistered at detach (an unload without the pre-check, at shutdown) is reported
// by live_use_count(), so the module manager faults the module and does not close its binary under that code; a
// FAULTED module's binary stays mapped until the process exits, after the module manager itself is gone.

namespace conjure::engine {

    /// <summary>
    /// Where the asset database finds the content of the modules, and which folders are its own already.
    /// </summary>
    struct module_content_indexing {
        std::shared_ptr<module_content_file_system> sources = nullptr;   // null: no content is indexed
        std::filesystem::path projectRoot = {};   // content below it is the game maker's own, so its root is writable
        std::filesystem::path assetsRoot = {};    // content that overlaps it is assets:// already and is not indexed
    };

    class assets_module_consumer final : public modules::module_consumer {
        private:
            struct module_record {
                modules::module_id id = {};
                std::string name = {};
                std::vector<std::string> importerIds = {};        // after detach: the ones it could not unregister
                std::vector<assets::asset_type_id> types = {};   // after detach: the ones it could not unregister
                bool contentMounted = false;
                bool contentIndexed = false;                      // the asset database's view holds a root for it
                bool detached = false;                            // detach ran; the record keeps only stuck types
            };

            assets::asset_type_registry *mTypes = nullptr;
            assets::importer_registry *mImporters = nullptr;
            std::shared_ptr<module_content_file_system> mContent = nullptr;
            module_content_indexing mIndexing = {};
            core::string_id mName = {};
            std::vector<module_record> mRecords = {};

        public:
            assets_module_consumer(
              assets::asset_type_registry &types,
              assets::importer_registry &importers,
              std::shared_ptr<module_content_file_system> content,
              module_content_indexing indexing = {}
            );
            ~assets_module_consumer() override;

        public:
            /// <summary>
            /// "assets".
            /// </summary>
            [[nodiscard]] core::string_id name() const noexcept override;

            /// <summary>
            /// REGISTRATION_CONFLICT for an importer id or type name already registered, a record without a
            /// factory, or an importer id / type name that is empty.
            /// </summary>
            [[nodiscard]] core::result<void> validate(
              modules::module_id id,
              const modules::module_registration_set &set,
              const modules::module_registry &registry
            ) override;

            /// <summary>
            /// Registers the importers and types and mounts the first content directory as modules://<name>/. The
            /// asset database gets the same folder under the same name, writable when it lies in the project, unless
            /// the folder is missing, overlaps the project's assets folder or holds the project.
            /// </summary>
            void attach(
              modules::module_id id,
              modules::module_context &context,
              const modules::module_registration_set &set
            ) override;

            /// <summary>
            /// IN_USE while an asset of one of the module's types is loaded or in flight, under either
            /// policy: the consumer cannot take assets from the scenes and scripts holding them, and the
            /// type's code must outlive them.
            /// </summary>
            [[nodiscard]] core::result<void> can_detach(modules::module_id id, modules::unload_policy policy) override;

            /// <summary>
            /// Unregisters the importers and types and unmounts the content. The manager frees the
            /// types' retired payloads as they are unregistered. A type or importer a registry refuses
            /// to unregister stays in the record, for live_use_count().
            /// </summary>
            void detach(modules::module_id id, modules::reload_context *reload) override;

            void restore(modules::module_id id, const modules::reload_context &reload) override;

            /// <summary>
            /// Before detach: how many of the module's asset types have a loaded or in-flight asset.
            /// After detach: how many of its types and importers are still registered (their code is
            /// the module's, so its binary must stay resident).
            /// </summary>
            [[nodiscard]] u32 live_use_count(modules::module_id id) const override;

            /// <summary>
            /// The backend behind modules://.
            /// </summary>
            [[nodiscard]] module_content_file_system &content() noexcept {
                return *mContent;
            }

        private:
            [[nodiscard]] module_record *find_record(modules::module_id id) noexcept;
            [[nodiscard]] const module_record *find_record(modules::module_id id) const noexcept;
            [[nodiscard]] bool index_content(
              const std::string &moduleName,
              const std::filesystem::path &moduleRoot,
              const std::filesystem::path &directory
            );
    };
}
