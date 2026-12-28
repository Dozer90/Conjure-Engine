#include "conjure/testing/doctest.h"

#include "conjure/assets/assets_error.h"
#include "conjure/core/error.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/editor/editor_error.h"
#include "conjure/engine/engine_error.h"
#include "conjure/scene/scene_error.h"

// editor_error.h: the protocol error codes, their wire names and the mapping of engine errors onto them.

using namespace conjure;
using namespace conjure::editor;

namespace {
    // True again if the factory that code sweep F625 removed comes back: the editor builds its errors with
    // core::make_error. The call is dependent, so the name need not exist for the concept to be false.
    template <typename EnumType>
    concept declares_make_editor_error = requires(EnumType code) { make_editor_error(code); };
}

TEST_SUITE("editor/editor_error") {

    TEST_CASE("protocol_error_code - every code has a unique wire name that parses back") {
        const std::span<const protocol_error_code> codes = all_error_codes();
        CHECK(codes.size() == static_cast<usize>(protocol_error_code::COUNT) - 1);
        for (const protocol_error_code code : codes) {
            const std::string_view name = to_string(code);
            CHECK_FALSE(name.empty());
            CHECK(parse_error_code(name) == code);
            for (const protocol_error_code other : codes) {
                if (other != code) {
                    CHECK(to_string(other) != name);
                }
            }
        }
        CHECK(to_string(protocol_error_code::INVALID_ARGS) == "INVALID_ARGS");
        CHECK(to_string(protocol_error_code::NONE) == "NONE");
        CHECK_FALSE(parse_error_code("not-a-code").has_value());
    }

    TEST_CASE("protocol_error_code - PROJECT_NOT_TRUSTED is a code of its own that a client can branch on") {
        CHECK(to_string(protocol_error_code::PROJECT_NOT_TRUSTED) == "PROJECT_NOT_TRUSTED");
        CHECK(parse_error_code("PROJECT_NOT_TRUSTED") == protocol_error_code::PROJECT_NOT_TRUSTED);
        const core::error refused = core::make_error(protocol_error_code::PROJECT_NOT_TRUSTED, "not trusted");
        CHECK(classify_error(refused) == protocol_error_code::PROJECT_NOT_TRUSTED);
        // INTERNAL stays the last code: it is the answer for everything no other code names.
        CHECK(all_error_codes().back() == protocol_error_code::INTERNAL);
    }

    TEST_CASE("protocol_error_code - STALE_STATE is a code of its own that a client can branch on") {
        CHECK(to_string(protocol_error_code::STALE_STATE) == "STALE_STATE");
        CHECK(parse_error_code("STALE_STATE") == protocol_error_code::STALE_STATE);
        const core::error stale = core::make_error(protocol_error_code::STALE_STATE, "the scene changed");
        CHECK(classify_error(stale) == protocol_error_code::STALE_STATE);
        CHECK(stale.code_name() == "STALE_STATE");
        // INTERNAL stays the last code.
        CHECK(all_error_codes().back() == protocol_error_code::INTERNAL);
    }

    TEST_CASE("protocol_error_code - READ_ONLY_MOUNT and UI_CONTRACT_NAME_TAKEN are codes of their own") {
        for (const protocol_error_code code :
             {protocol_error_code::READ_ONLY_MOUNT, protocol_error_code::UI_CONTRACT_NAME_TAKEN}) {
            CAPTURE(to_string(code));
            CHECK(parse_error_code(to_string(code)) == code);
            CHECK(classify_error(core::make_error(code, "refused")) == code);
        }
        CHECK(to_string(protocol_error_code::READ_ONLY_MOUNT) == "READ_ONLY_MOUNT");
        CHECK(to_string(protocol_error_code::UI_CONTRACT_NAME_TAKEN) == "UI_CONTRACT_NAME_TAKEN");
        CHECK(all_error_codes().back() == protocol_error_code::INTERNAL);
    }

    TEST_CASE("protocol_error_code - UNDO_TOO_LARGE is a code of its own that a client can branch on") {
        CHECK(to_string(protocol_error_code::UNDO_TOO_LARGE) == "UNDO_TOO_LARGE");
        CHECK(parse_error_code("UNDO_TOO_LARGE") == protocol_error_code::UNDO_TOO_LARGE);
        const core::error refused = core::make_error(protocol_error_code::UNDO_TOO_LARGE, "too large to undo");
        CHECK(classify_error(refused) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(all_error_codes().back() == protocol_error_code::INTERNAL);
    }

    TEST_CASE("protocol_error_code - SAFE_MODE is a code of its own that a client can branch on") {
        CHECK(to_string(protocol_error_code::SAFE_MODE) == "SAFE_MODE");
        CHECK(parse_error_code("SAFE_MODE") == protocol_error_code::SAFE_MODE);
        const core::error refused = core::make_error(protocol_error_code::SAFE_MODE, "off in Safe Mode");
        CHECK(classify_error(refused) == protocol_error_code::SAFE_MODE);
        CHECK(all_error_codes().back() == protocol_error_code::INTERNAL);
    }

    TEST_CASE("protocol_error_code - make_error carries the editor category, the code and the message") {
        const core::error error = core::make_error(protocol_error_code::ENTITY_NOT_FOUND, "no such entity");
        CHECK(error.is(protocol_error_code::ENTITY_NOT_FOUND));
        CHECK(error.is_category<protocol_error_code>());
        CHECK(error.category_name() == "editor");
        CHECK(error.code_name() == "ENTITY_NOT_FOUND");
        CHECK(error.message() == "no such entity");
    }

    TEST_CASE("classify_error - keeps editor codes and maps engine categories") {
        CHECK(classify_error(core::make_error(protocol_error_code::BUSY)) == protocol_error_code::BUSY);
        CHECK(classify_error(core::error(core::error_code::NOT_FOUND)) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(classify_error(core::error(core::error_code::INVALID_ARGUMENT)) == protocol_error_code::INVALID_ARGS);
        CHECK(classify_error(core::error(core::error_code::UNSUPPORTED)) == protocol_error_code::NOT_AVAILABLE);
        CHECK(classify_error(core::error(core::error_code::TIMEOUT)) == protocol_error_code::TIMEOUT);
        CHECK(classify_error(core::error(core::error_code::CANCELLED)) == protocol_error_code::CANCELLED);
        CHECK(
          classify_error(core::error::from(scene::scene_error::GUID_NOT_FOUND)) == protocol_error_code::ENTITY_NOT_FOUND
        );
        CHECK(
          classify_error(
            core::error::from(ecs::ecs_error::COMPONENT_NOT_PRESENT)
          ) == protocol_error_code::COMPONENT_NOT_FOUND
        );
        CHECK(
          classify_error(core::error::from(ecs::ecs_error::UNKNOWN_COMPONENT)) == protocol_error_code::TYPE_NOT_FOUND
        );
        CHECK(
          classify_error(core::error::from(assets::assets_error::NOT_FOUND)) == protocol_error_code::ASSET_NOT_FOUND
        );
    }

    TEST_CASE("regression - code sweep F656 classify_error answers PATH_NOT_FOUND for a project that is not there") {
        // A missing project directory is a missing path; ASSET_NOT_FOUND stays for asset references.
        CHECK(
          classify_error(
            core::error::from(engine::engine_error::PROJECT_NOT_FOUND)
          ) == protocol_error_code::PATH_NOT_FOUND
        );
        CHECK(
          classify_error(core::error::from(assets::assets_error::NOT_FOUND)) == protocol_error_code::ASSET_NOT_FOUND
        );
        CHECK(
          classify_error(
            core::error::from(scene::scene_error::PREFAB_NOT_LOADED)
          ) == protocol_error_code::ASSET_NOT_FOUND
        );
        CHECK(classify_error(core::error(core::error_code::IO_FAILURE)) == protocol_error_code::IO_ERROR);
        CHECK(classify_error(core::error(core::error_code::PERMISSION_DENIED)) == protocol_error_code::IO_ERROR);
    }

    TEST_CASE("classify_error - anything unknown is INTERNAL") {
        CHECK(classify_error(core::error(core::error_code::INVALID_STATE)) == protocol_error_code::INTERNAL);
    }

    TEST_CASE("regression - code sweep F625 protocol_error_code has no factory beside core::make_error") {
        CHECK_FALSE(declares_make_editor_error<protocol_error_code>);
        CHECK_FALSE(testing::declares_own_make_error<protocol_error_code>);
    }
}
