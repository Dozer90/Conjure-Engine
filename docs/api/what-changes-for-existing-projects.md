[Create with Conjure](index.md)

# What Changes for Existing Projects
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
If you already have a game in Conjure, use this page to check what might look, sound, or play differently
after an update. Keep a copy of your project before you open it in a newer editor.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Since the 16 December 2026 Package

If you still use the 16 December package, check the sections that apply to your game before updating.

### Project Files Ending in .cnjr

When you open an older project, the editor asks before renaming `project.json` to a file such as
`MyGame.cnjr`. The contents stay the same, but older editors cannot open the project after that. Cancelling
leaves the file alone and the project closed. Keep the [project file](project-settings.md#the-project-file)
beside `assets`. If a folder holds several `.cnjr` files, choose the one to open.

A command-line export cannot ask. Open the project in the editor once to rename the file, or rename it
yourself first. Update tools that refer to `project.json` by name. An exported game still needs its own
`project.json`. Leave that file as it is.

### Opening The Project

- **While a project opens.** On Windows and Linux with X11, a [small startup window](getting-conjure.md#your-first-start)
  can appear between projects. If Conjure needs your answer to a question, the question appears in the editor after
  the startup window closes.
- **File Recovery.** After an interruption you may see unsaved changes when you reopen the project.
  Check the scene before saving. If the original file has changed or disappeared, the recovered scene
  opens without a file name. Use [Save As](editor-tour.md#saving-a-scene) to keep a separate copy.
- **A `scripts` folder beside `assets`.** Let the editor move your scripts when it offers to. It puts them in
  `assets/scripts` and moves `Game.csproj` up to the project folder. Check relative paths to libraries in that
  file. Until you move them, those scripts stay out of the game and block export.
  See [Your first C# script](first-csharp-script.md#moving-an-older-project).
- **C# files in `assets`.** Every C# file in the `assets` folder is now part of your game. Move out any that
  you only stored there. `Game.csproj` can no longer refer to another C# project. Put that project's scripts
  into `assets`, or refer to its DLL.
- **A longer first start.** Conjure imports your `.gltf` and `.glb` models, textures, and fonts again.
  With [**Hot reload**](#scripts-and-input) on, it also rebuilds your C# scripts.
- **UI names.** If you get `UI_CONTRACT_NAME_TAKEN`, check the document's `contract.name`. A contract
  can no longer take `Conjure`, `System`, or the name of a public, non-generic Conjure type such as
  `Log`, `Time`, `Camera`, or `Timer`. Change it to a name such as `GameTimer`, run `ui.generate` again,
  and use the new name in your scripts. See [Generated UI code](generated-ui-code.md#name-problems).
- **Startup scene.** If this setting is empty, the first scene you save under the project's assets folder
  becomes the scene the game starts in. To choose another, change **Startup scene** in
  [Project settings](project-settings.md).

### Scripts and Input

- **One script of each class per object.** When an older file has duplicates, Conjure loads
  the first and warns in the Console. Check its values before saving. In a script, use
  [`GetScript<T>()`](first-csharp-script.md#attach-the-script) to find an existing instance.
  Calling `AddScript<T>()` again throws `InvalidOperationException`.
- **Loading time.** Before `OnCreate`, Conjure can now wait for assets in script fields, including lists
  and assets reached through prefabs. Scene references wait for a scene load request. To defer a large
  asset, [leave the field empty](first-csharp-script.md#when-an-asset-loads), assign it when you need it,
  and check `IsLoaded` before use.
- **Scripting** > **Hot reload** now takes effect. If you turned it off, saved edits and changes to
  Conjure's scripting libraries can leave your scripts waiting for a build. Choose **Assets** >
  **Compile scripts**, press **Play**, or [turn Hot reload on](project-settings.md#scripting).
- **`Timer`.** Conjure now has a type of this name. If a script also uses `System.Threading` or
  `System.Timers`, write the full name there, such as `System.Threading.Timer`.
- **Presses in `OnFixedUpdate`.** `Input.IsKeyPressed`, `Input.IsKeyReleased`, and the same checks for mouse
  and gamepad buttons now report each press or release there once. Before, one could be missed or counted twice.
- **Mouse position and screen size.** While you play in the editor, `Input.MousePosition` and `Screen` now
  describe the picture in the Game view, not the editor window. Remove any correction your scripts made for that.

### Rotations and Saved Files

If you made a prefab from an instance of another prefab, new copies now belong to the file you place.
Copies already saved in a scene keep their old links. Check the path in the Inspector before using **Apply**.

A script that sets an unusable rotation, such as four zeroes or a value containing `NaN`, now gets an
error and leaves the object unchanged. Start a new transform with `TransformData.Identity`.
Both `default(TransformData)` and `new TransformData()` give you four zeroes for the rotation.

An old scene or prefab with such a rotation still opens. Conjure resets the rotation to no turn. For each
file, the Console names the first ten affected objects and counts any others. Check which way those objects
face, turn them if needed, and save the scene or prefab to keep the repair.

A script field that points outside a prefab or to a deleted object now saves an empty reference. An
old reference that only made sense in the previous session also appears empty when Conjure recognises
the field. Check the script in the Inspector and assign the object again on each placed copy. Copying
an object or using Undo in the same scene still keeps its links to other objects.

The first time you save an old file, you may see many changes in version control. For example, a number
written as `0.10000000149011612` can now read `0.1`. The value in the game is the same. Opening the file
alone does not rewrite its numbers.

### Models and Pictures

- **Sprite controls.** Look for **Animated** in **Sprite** to change a clip. An older object
  with animation alone still shows a separate section. Adding **Sprite** brings the controls
  together. See [Sprite Sheets And Clips](sprite-sheets.md).
- **Reimport after Apply.** When you export a model again, its prefab can now pick up new parts
  and changes alongside edits you made with **Apply**. If an older edited prefab has no record
  of the original parts, Conjure leaves it alone. Check the Console after
  [reimporting the model](editor-tour.md#models-and-their-prefabs).
- **Missing pictures.** A missing, unsupported, or damaged picture now leaves a slot empty while the
  rest of the model imports. Check the Console to see which texture needs attention. Replace a
  separate picture at the same path, or export the model again with a repaired picture inside it.
  Then right-click the model in **Assets** and choose **Reimport**. Materials that used the original
  texture can find it again.
- **Transparent edges.** Distant sprites and cutouts can lose a dark fringe. If you brightened the
  edges to compensate, check the picture again at a distance. See [Sprite sheets](sprite-sheets.md).
- **Reflections.** A negative scale on one axis now keeps the front of a mesh lit and casting shadows,
  even when the scale comes from a parent. If you reversed the faces in your modelling tool to work
  around disappearing surfaces, check them again.

### Models With More Than Eight Materials

- **Copies in the scene** keep the whole mesh and its eight material slots. A surface past the eighth
  can now share an earlier slot with the same material. Check any material you changed on that slot.
  A material with no match still uses the last slot.
- **To see every material**, drag the model from **Assets** into the scene again. The editor makes a prefab
  beside the model and places a copy of it, with the extra materials on children. For example, a mesh with
  20 different materials gets two children, for the next eight and the last four. Repeat your changes on the
  new copy, then delete the old one. If a prefab of your own already has the model's name, rename that first.
  See [Models and their prefabs](editor-tour.md#models-and-their-prefabs).
- **A mesh that needs more than 32 groups of eight slots** stays whole, and the Console names the first part
  that draws with a different material. Split the mesh in your modelling tool.

### Collisions and Sound

- **Changing a solid collider to a trigger.** If the objects stay in contact, `OnCollisionExit` now comes
  before `OnTriggerEnter`. Check scripts that count objects inside a zone. If you already have a method
  named `OnTriggerStay(Entity other)`, use `override` to receive continuing overlaps.
- **Playing a clip that is loading.** A manual `Play()` can now wait for the clip and keep a fade you
  requested with it. If the sound is no longer wanted when the player leaves an area, call `Stop()`.
- **Live colliders.** Check the next physics step after you resize a collider or change its surface.
  Clearing the last shape asset takes away collision. If the physics engine refuses a replacement and
  the old shape stays in place, check the Console for the reason.
- **Letting go of a body.** A static body starts at rest when you make it dynamic, but a kinematic body
  following its transform keeps the speed of its last move. To drop a carried object straight down,
  set its velocity to zero as you make it dynamic.
- **Walking under a crate.** A character allowed to walk under objects can carry a crate up to its own mass
  on its head. Try a slow walk, then a quick start. Friction can carry a low box along, but it can slide off
  or tip over, and the character cannot climb stairs with the box on its head.
- **Child colliders.** A solid collider on a child without its own body or character controller now
  joins the nearest active parent rigid body. A cart and its wheels can move as one. The parent's layer and
  surface apply. Move collision callbacks to a script on the parent. For a raycast, `RaycastHit.Entity`
  gives you the body and `RaycastHit.Part` tells you which object you hit. Give a child its own rigid
  body to keep it separate.
- **Exceptions.** A child trigger stays separate and ignores the body it travels with. Solid children
  stay separate if the parent's own colliders are all triggers. A dynamic body leaves out a child's
  mesh collider. Use simple shapes such as boxes instead.
- **Objects switched off.** A wall that is off no longer blocks the way. Its children also stop colliding,
  and their audio sources stop. To hide a wall and keep it solid, switch off its renderer alone.
- **A silent game.** If every listener in a scene is off, even music falls silent. Enable a listener and
  its object and parents. A scene with no listeners still plays sound. Old scenes keep the listener's
  **Active** choice as its component switch. In scripts, replace `AudioListenerData.Active` with
  `entity.IsComponentEnabled<AudioListenerData>()` to read it or
  `entity.SetComponentEnabled<AudioListenerData>(true)` to turn it on.
- **Streamed music.** Listen through a slow scene load with a long streamed track that keeps playing.
  Conjure can now feed the sound device while the game waits for the scene.
- **Moving sounds.** If you set **Doppler factor** above zero, a passing sound now changes pitch.
  To keep the old sound, set it to zero in **Project Settings** and reopen the project.

### The Camera Picture

- **Post-processing.** A volume with **Priority** above 0 now wins over an existing camera override.
  To keep the old look, raise [Priority on Post process](post-processing.md#choose-which-settings-win)
  to match the highest volume priority.

- **Orthographic cameras.** Point lights and spotlights now reach the correct parts of the picture.
  Ambient occlusion keeps the same reach on screen at every depth. Check the lighting near the edges
  of the picture and behind distant objects.
- **Crowded shadows.** When shadow space runs out, a nearby, bright light with a long range can now
  take the place of a less important light. To keep a particular shadow visible, turn off shadows on
  lights that need them less.

- **Scene brightness.** With **Match game exposure** on, the lit 3D Scene view now skips exposure and
  tone mapping when the game camera skips post-processing. Try turning the option off before changing
  your lights to compensate.
- **Menus.** By default, light buttons now brighten and gain an inner border on hover or focus.
  Check any [button states](ui-elements.md) you set to make that feedback clearer. A child that fills
  a grid cell can also move by a pixel at the edge. Check whether you still need any overlap you added
  to cover a seam.
- **Far plane** on a perspective camera now measures distance from the camera. An object near the edge of the
  picture can disappear sooner than before. Raise **Far plane** to see it again. Turning in place no longer
  changes the distance limit. Orthographic cameras keep their flat limit.
- **Several cameras.** An exported game now shows the same camera as the Game view: among the cameras with
  **Is main** on, the one with the highest **Priority**. Before, a camera with a lower number could cover it.
- **Exposure compensation** now brightens the picture above zero and darkens it below zero. To keep the
  previous brightness, reverse the sign of a non-zero value, for example from `2` to `-2`.
- **Automatic exposure** now measures only what the camera draws, so empty space around a scene without a sky
  no longer brightens the picture. **Min EV100** used to act 3 higher than its number. If you set it, add 3 to
  keep the look of dark scenes.
- **Overlapping sprites** with the same **Layer** and **Order** now keep one fixed order, which can differ from
  what you saw before. Give the one in front a higher **Order**.

### Exporting An Existing Game

- **Platform Target.** Choose a target in the [Export window](exporting.md#exporting-your-game) before
  your first export. The editor remembers the choice for this project after a successful export.

- **Assets used by scripts.** A script field or a complete asset path in a C# string can bring more
  files into the game. Review [what goes into the pack](exporting.md#what-goes-into-the-pack).
  For paths assembled while the game runs, list the possible files in [Always Export](project-settings.md#assets).
  Your existing list still works. The project file still calls it `assets.always_include`.
- **Add-ons.** If you added an add-on while the editor was open, reopen the project before exporting.
  If a preset build was interrupted and there is no finished backup,
  [rebuild the named add-on](exporting.md#c-add-ons) before shipping.
- **Game icon.** If you picked a picture for the start screen, check it before you export.
  The [exported game](exporting.md#your-games-icon) now uses it too.
- If an export stops at a font, check its licence type and supply the licence text it asks for.
  [Fonts](fonts.md) explains what each type lets you include.
- **Automated exports into the same folder.** The editor's `--export` option and `project.export` now refuse
  a folder that already holds an exported game. To replace it, add `--overwrite` on the command line or pass
  `"overwrite": true` to `project.export`.
- **A startup check.** Both also run the copied game for 60 frames without a window. If startup fails, the
  previous export stays in place. Check the error and fix the game before shipping it. For a copy you cannot
  run on that computer, use `--no-check-startup` or pass `"checkStartup": false`.
- **The program's name.** The exported program now takes the game's name instead of `conjure_runtime`, for
  example `MyGame.exe` on Windows or `MyGame` on Linux. Update any shortcuts or launch scripts. The game's log
  is no longer beside the game but in the player's account.
  [Exporting](exporting.md#what-the-folder-holds) lists the folders.

### Plugins and Tools

- **Camera pictures.** While the game runs, `view.screenshot` now includes visible game UI by default
  in a lit picture from the game camera or a camera you name. Pass `"gameUi": false` for the scene
  alone. That requires a camera.
- **Native plugins** need rebuilding against this version. Ask the publisher for a matching build if
  you did not write the plugin. A plugin that adds an engine subsystem is refused. If your game requires
  it, the project cannot start until the plugin changes. Use components and systems instead.
- If you maintain a plugin, check the results of JSON edits and log level changes. An ignored result can
  stop a build that treats warnings as errors. A monitor's work area now has a separate position and size.
  On Windows, the position is negative for screens to the left of or above the main one. If your own program
  loads modules, its frame check now receives a pointer that you supply, and searching a folder returns both
  the number of modules added and the rejected ones.
  See [Creating a Module](../handbook/extensions/creating-a-module.md).
- On **Windows**, Conjure looks for a tool named without a path beside the running program and in
  folders with absolute paths on `PATH`. For a tool in the working folder, give its path, for example
  `./tool.exe`.
<!-- doc-content:body:end -->
