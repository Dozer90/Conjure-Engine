#pragma once

#include "conjure/editor/kit/tokens.h"

#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"

#include <array>
#include <string_view>

// How an asset's tile looks in the Assets panel (#183): the filled icon and the band's colour of its file type, and its
// caption. Pure; the tile itself is the kit's (kit::grid_view with grid_view_props::bands).

namespace conjure::editor::ui {

    /// <summary>
    /// A texture's icon: what its tile shows until its picture is there (asset_pictures.h).
    /// </summary>
    inline constexpr std::string_view TEXTURE_TILE_ICON = "tile.texture";

    /// <summary>
    /// An audio clip's icon, by its kind (clip_kinds.h, #383).
    /// </summary>
    inline constexpr std::string_view SOUND_TILE_ICON = "tile.sound";
    inline constexpr std::string_view MUSIC_TILE_ICON = "tile.music";

    /// <summary>
    /// A C# script's icon (#424).
    /// </summary>
    inline constexpr std::string_view SCRIPT_TILE_ICON = "tile.script";

    /// <summary>
    /// A file type's icon (of the kit's "tile.*" set) and band.
    /// </summary>
    struct asset_tile_look {
        std::string_view icon = "tile.file";
        kit::colour_token band = kit::colour_token::BAND_FILE;

        [[nodiscard]] bool operator==(const asset_tile_look &) const = default;
    };

    /// <summary>
    /// The look of an asset by its type's registered name ("conjure.renderer.texture"), or by its importer's id
    /// ("conjure.renderer.gltf"), which is all its record says until it is imported for the first time. Any other type,
    /// and a file no importer reads, has the look of a file.
    /// </summary>
    [[nodiscard]] constexpr asset_tile_look look_of_asset(std::string_view type) noexcept {
        struct typed_look {
            std::string_view type = {};
            asset_tile_look look = {};
        };
        constexpr std::array<typed_look, 25> LOOKS = {{
            {"conjure.scene.scene", {"tile.scene", kit::colour_token::BAND_SCENE}},
            {"conjure.scene.prefab", {"tile.prefab", kit::colour_token::BAND_PREFAB}},
            {"conjure.renderer.model", {"tile.model", kit::colour_token::BAND_MODEL}},
            {"conjure.renderer.mesh", {"tile.model", kit::colour_token::BAND_MODEL}},
            {"conjure.renderer.texture", {TEXTURE_TILE_ICON, kit::colour_token::BAND_TEXTURE}},
            {"conjure.renderer.material", {"tile.material", kit::colour_token::BAND_MATERIAL}},
            {"conjure.renderer.environment", {"tile.environment", kit::colour_token::BAND_ENVIRONMENT}},
            {"conjure.audio.clip", {SOUND_TILE_ICON, kit::colour_token::BAND_SOUND}},
            {"conjure.text.font", {"tile.font", kit::colour_token::BAND_FONT}},
            {"conjure.text.font_file", {"tile.font", kit::colour_token::BAND_FONT}},
            {"conjure.ui.document", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.ui.registry", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.ui.contracts_manifest", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.scripting.script_source", {SCRIPT_TILE_ICON, kit::colour_token::BAND_SCRIPT}},
            {"conjure.physics.collision_mesh", {"tile.model", kit::colour_token::BAND_MODEL}},
            // Importers whose id is not their type's name.
            {"conjure.scene.scene_importer", {"tile.scene", kit::colour_token::BAND_SCENE}},
            {"conjure.scene.prefab_importer", {"tile.prefab", kit::colour_token::BAND_PREFAB}},
            {"conjure.renderer.gltf", {"tile.model", kit::colour_token::BAND_MODEL}},
            {"conjure.physics.collision_mesh_importer", {"tile.model", kit::colour_token::BAND_MODEL}},
            {"conjure.text.font_importer", {"tile.font", kit::colour_token::BAND_FONT}},
            {"conjure.text.font_file_importer", {"tile.font", kit::colour_token::BAND_FONT}},
            {"conjure.ui.document_importer", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.ui.registry_importer", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.ui.contracts_manifest_importer", {"tile.ui", kit::colour_token::BAND_UI}},
            {"conjure.scripting.script_source_importer", {SCRIPT_TILE_ICON, kit::colour_token::BAND_SCRIPT}},
        }};
        for (const typed_look &known : LOOKS) {
            if (known.type == type) {
                return known.look;
            }
        }
        return {};
    }

    /// <summary>
    /// The registered name of the type of asset an importer makes ("conjure.scene.prefab" of
    /// "conjure.scene.prefab_importer", "conjure.renderer.model" of the glTF importer's id), for a record that says no
    /// more until its first import; an importer named as its type is that name already.
    /// </summary>
    [[nodiscard]] constexpr std::string_view asset_type_of_importer(std::string_view importer) noexcept {
        if (importer == "conjure.renderer.gltf") {
            return "conjure.renderer.model";
        }
        constexpr std::string_view SUFFIX = "_importer";
        return importer.ends_with(SUFFIX) ? importer.substr(0, importer.size() - SUFFIX.size()) : importer;
    }

    /// <summary>
    /// A tile's caption: the file's name without the ending that says its type, which the tile shows ("title_scene" of
    /// "levels/title_scene.scene.json", "grass" of "grass.png"). A name never becomes empty (".gitkeep" stays whole).
    /// 'icon' is the tile's: under the general file icon, which says no type, the name keeps its ending ("notes.txt").
    /// </summary>
    [[nodiscard]] inline std::string_view asset_tile_caption(std::string_view path, std::string_view icon) noexcept {
        const usize slash = path.rfind('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        if (icon == asset_tile_look{}.icon) {
            return name;
        }
        constexpr std::array<std::string_view, 6> DOUBLE_ENDINGS = {
            ".scene.json", ".prefab.json", ".ui.json", ".uiregistry.json", ".contracts.json", ".font.json",
        };
        for (const std::string_view ending : DOUBLE_ENDINGS) {
            if (name.size() > ending.size() && core::str::ends_with(name, ending)) {
                return name.substr(0, name.size() - ending.size());
            }
        }
        const usize dot = name.rfind('.');
        return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
    }

    /// <summary>
    /// The folder of a listed asset below the open one ("textures/ui" of "textures/ui/cell.png"), "" for one in it: a
    /// tile's second line while a filter lists assets of many folders.
    /// </summary>
    [[nodiscard]] inline std::string_view asset_tile_folder(std::string_view path) noexcept {
        const usize slash = path.rfind('/');
        return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
    }
}
