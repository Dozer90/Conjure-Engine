#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/headless_runner.h"

#include <filesystem>
#include <string>
#include <string_view>

// samples/stress_test, the project an agent builds from its command file, as the integration case and the full-frame
// benchmark replay it (docs/design/08_testing.md 2.3, 6.1 and 7.1): stage a copy, replay the command file through an
// in-process headless editor over the copy, then boot the scene the replay saved. The names and counts here are those
// of the committed sample; the sample folder itself is the caller's (each target defines its own path to it), so the
// functions take it as an argument. headless_editor_options and MISSING_DOTNET_EXECUTABLE serve any test's in-process
// headless editor, not only this sample's. Exists where the editor core is built.
//
//   const temp_directory scratch("stress");
//   const core::result<std::filesystem::path> project = stage_stress_sample(sample, scratch.file("project"));
//   CONJURE_REQUIRE_OK(project);
//   const core::result<stress_sample_replay> replay =
//     replay_stress_sample(sample, project.value(), scratch.file("user_config"));
//   CONJURE_REQUIRE_OK(replay);
//   REQUIRE(replay.value().summary.failed == 0);   // then boot the project: its startup scene is the saved one

namespace conjure::testing {

    /// <summary>
    /// The command file that builds the sample's scene, below the sample folder.
    /// </summary>
    inline constexpr std::string_view STRESS_SAMPLE_COMMAND_FILE = "commands/build_stress_test.json";

    /// <summary>
    /// The scene the command file saves, below the project folder; project.json names it the startup scene.
    /// </summary>
    inline constexpr std::string_view STRESS_SAMPLE_SCENE_FILE = "assets/scenes/stress_test.scene.json";

    /// <summary>
    /// The folder of the scenes a replay in place leaves in the sample (the sample's .gitignore ignores it); a stage
    /// leaves it out.
    /// </summary>
    inline constexpr std::string_view STRESS_SAMPLE_GENERATED_SCENES = "assets/scenes";

    /// <summary>
    /// The sidecar of the committed cube mesh, below the sample folder, and the sub asset whose uuid every box's mesh
    /// renderer names.
    /// </summary>
    inline constexpr std::string_view STRESS_SAMPLE_MESH_META_FILE = "assets/meshes/cube.gltf.meta";
    inline constexpr std::string_view STRESS_SAMPLE_MESH_SUB_ASSET = "mesh/0";

    /// <summary>
    /// The command file builds a STRESS_SAMPLE_GRID_SIDE x STRESS_SAMPLE_GRID_SIDE grid of dynamic boxes and four
    /// entities more: the static Ground (the one other rigid body), its child GroundVisual, MainCamera and Sun.
    /// </summary>
    inline constexpr u32 STRESS_SAMPLE_GRID_SIDE = 100;
    inline constexpr u32 STRESS_SAMPLE_BOX_COUNT = STRESS_SAMPLE_GRID_SIDE * STRESS_SAMPLE_GRID_SIDE;
    inline constexpr u32 STRESS_SAMPLE_ENTITY_COUNT = STRESS_SAMPLE_BOX_COUNT + 4;
    inline constexpr u32 STRESS_SAMPLE_BODY_COUNT = STRESS_SAMPLE_BOX_COUNT + 1;

    /// <summary>
    /// How long a test's headless editor lets a request wait for an asynchronous reply (editor_options::
    /// timeoutSeconds).
    /// </summary>
    inline constexpr f64 HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS = 30.0;

    /// <summary>
    /// The dotnet a test's headless editor is given (editor_context::set_dotnet_executable): a name no machine has,
    /// so a script build a command file did not mean to start fails cleanly instead of running the user's SDK.
    /// </summary>
    inline constexpr std::string_view MISSING_DOTNET_EXECUTABLE = "conjure-test-support-no-dotnet-here";

    /// <summary>
    /// What replay_stress_sample observed. The run counts as clean when summary.failed and summary.exitCode are 0
    /// and summary.executed equals requestCount.
    /// </summary>
    struct stress_sample_replay {
        editor::exec_summary summary = {};      // the headless runner's counts and exit code
        usize requestCount = 0;                 // the requests the command file holds
        u32 entityCount = 0;                    // the entities of the editor's scene after the last request
        std::string output = {};                // the NDJSON the runner wrote: responses, events, warnings
    };

    /// <summary>
    /// The options of a test's in-process headless editor over 'project': headless, no protocol server (aiPort 0),
    /// the engine at WARN (engineArguments "--log-level warn"), 'userConfig' as the user configuration folder (never
    /// the user's real one), HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS, recent projects not recorded, and the project
    /// trusted for this editor only, as --trust-project does; no trust store is named, so nothing is remembered
    /// (docs/design/04_editor.md D27). Every other option keeps its default.
    /// </summary>
    [[nodiscard]] editor::editor_options headless_editor_options(
      const std::filesystem::path &project,
      const std::filesystem::path &userConfig
    );

    /// <summary>
    /// The uuid of the cube mesh as the sample's STRESS_SAMPLE_MESH_META_FILE records it for
    /// STRESS_SAMPLE_MESH_SUB_ASSET: the uuid the command file gives every box's mesh renderer. Errors: the error of
    /// reading the sidecar below 'sampleDirectory' (a missing file included), the error of assets::parse_asset_meta,
    /// and NOT_FOUND naming the sidecar and the sub asset when the sidecar records no such sub asset.
    /// </summary>
    [[nodiscard]] core::result<assets::asset_id> stress_sample_mesh_id(const std::filesystem::path &sampleDirectory);

    /// <summary>
    /// Copies the sample into 'destination' with stage_sample_project, leaving out STRESS_SAMPLE_GENERATED_SCENES as
    /// well as what every stage leaves out (.conjure, bin, obj and the commands folder), and returns the staged
    /// root. Errors: those of stage_sample_project.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> stage_stress_sample(
      const std::filesystem::path &sampleDirectory,
      const std::filesystem::path &destination
    );

    /// <summary>
    /// Replays the sample's STRESS_SAMPLE_COMMAND_FILE through an in-process headless editor over 'project' (the
    /// options of headless_editor_options, with MISSING_DOTNET_EXECUTABLE as its dotnet) and returns what the run
    /// did. A failed request is no error of this call: the run stops at it, as --exec without --keep-going does,
    /// and the summary and the output say which it was. The editor is shut down before this returns, so an
    /// engine that boots the saved scene afterwards is the only one alive. A fresh copy has no startup scene yet,
    /// so the editor logs one STARTUP_SCENE_FAILED warning and the output opens with it. Errors: the error of
    /// editor::headless_runner::load_command_file (a missing or malformed command file) before any editor starts,
    /// and the error of editor_application::initialise when the editor does not start.
    /// </summary>
    [[nodiscard]] core::result<stress_sample_replay> replay_stress_sample(
      const std::filesystem::path &sampleDirectory,
      const std::filesystem::path &project,
      const std::filesystem::path &userConfig
    );
}
