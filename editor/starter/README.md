# Starter content

Run `python tools/make_starter.py` from the checkout with `CONJURE_JXL_TOOLS` set to the folder containing
libjxl 0.13's cjxl. Keep the five C# files here as inputs. The tool draws the sprites and textures, samples the
linear sky maps, synthesises the sounds, writes the materials and scenes, and fingerprints each file for copying.
Run it again after editing any script. Commit the sources and finished files together.

Each project gets its own ordinary files. A starter item has the same ID in every project because the asset
database belongs to that project. A material, a scene, and a separately selected copy can all refer to the same
texture without rewriting IDs. A person's edits never reach the editor's copy or another project. A different
item must never reuse the ID. The template trees include their dependencies so each can be copied and opened
as a project on its own. A template's cube mesh comes from the editor's built-in content.

## Controls

* In **2D Game**, use the arrow keys to collect the three stars. Press R to restart.
* In **First Person**, walk with WASD, look around with the mouse, and press Space to jump onto the last
  platform and collect the glowing block. Press R to restart.
