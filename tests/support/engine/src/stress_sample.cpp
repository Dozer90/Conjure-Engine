#include "conjure/testing/stress_sample.h"

#include "conjure/testing/sample_project.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/error.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/scene/scene.h"

#include <array>
#include <sstream>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

editor::editor_options testing::headless_editor_options(
  const std::filesystem::path &project,
  const std::filesystem::path &userConfig
) {
    editor::editor_options options = {};
    options.headless = true;
    options.aiPort = u16{0};
    options.engineArguments = {"--log-level", "warn"};
    options.userConfigDirectory = userConfig;
    options.projectPath = project;
    options.timeoutSeconds = HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS;
    options.recordRecentProjects = false;
    options.trustProject = true;
    return options;
}

core::result<assets::asset_id> testing::stress_sample_mesh_id(const std::filesystem::path &sampleDirectory) {
    core::vfs::native_file_system sample(sampleDirectory, true);
    CONJURE_TRY_ASSIGN(const std::string text, sample.read_text_file(STRESS_SAMPLE_MESH_META_FILE));
    CONJURE_TRY_ASSIGN(const assets::asset_meta meta, assets::parse_asset_meta(text));
    const assets::sub_asset_entry *mesh = meta.find_sub_asset(STRESS_SAMPLE_MESH_SUB_ASSET);
    if (mesh == nullptr) {
        return core::make_error(
          core::error_code::NOT_FOUND,
          "'{}' records no '{}'",
          STRESS_SAMPLE_MESH_META_FILE,
          STRESS_SAMPLE_MESH_SUB_ASSET
        );
    }
    return mesh->id;
}

core::result<std::filesystem::path> testing::stage_stress_sample(
  const std::filesystem::path &sampleDirectory,
  const std::filesystem::path &destination
) {
    const std::array<std::string_view, 1> excludes = {STRESS_SAMPLE_GENERATED_SCENES};
    sample_stage_options options = {};
    options.sampleDirectory = sampleDirectory;
    options.destination = destination;
    options.excludeRelative = excludes;
    return stage_sample_project(options);
}

core::result<stress_sample_replay> testing::replay_stress_sample(
  const std::filesystem::path &sampleDirectory,
  const std::filesystem::path &project,
  const std::filesystem::path &userConfig
) {
    CONJURE_TRY_ASSIGN(
      const std::vector<editor::protocol_request> requests,
      editor::headless_runner::load_command_file(sampleDirectory / STRESS_SAMPLE_COMMAND_FILE)
    );

    editor::editor_application application = {};
    CONJURE_TRY(application.initialise(headless_editor_options(project, userConfig), {}));
    application.context().set_dotnet_executable(std::string(MISSING_DOTNET_EXECUTABLE));

    stress_sample_replay replay = {};
    replay.requestCount = requests.size();
    std::ostringstream output = {};
    editor::headless_runner runner = {};
    replay.summary = runner.run_requests(application, requests, output, false);
    replay.entityCount = application.context().scene().world().entity_count();
    application.shutdown();
    replay.output = output.str();
    return replay;
}
