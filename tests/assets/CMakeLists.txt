conjure_add_test_module(assets
    SOURCES
        assets_test_support.cpp
        assets_test_support.h
        test_asset_cache.cpp
        test_asset_cooker.cpp
        test_asset_database.cpp
        test_asset_extension_desc.cpp
        test_asset_handle_lifetime.cpp
        test_asset_importer.cpp
        test_asset_loader.cpp
        test_asset_manager.cpp
        test_asset_manager_load.cpp
        test_asset_meta.cpp
        test_asset_pack.cpp
        test_asset_payload.cpp
        test_asset_ref.cpp
        test_asset_sequences.cpp
        test_asset_slot.cpp
        test_asset_source.cpp
        test_asset_type_registry.cpp
        test_asset_types.cpp
        test_assets.cpp
        test_assets_error.cpp
        test_assets_native_fs.cpp
        test_binary_asset.cpp
        test_cooked_blob.cpp
        test_deferred_imports.cpp
        test_durations.cpp
        test_export_roundtrip.cpp
        test_file_watcher.cpp
        test_hot_reload.cpp
        test_import_cache.cpp
        test_log_category.cpp
)

# The long run of test_asset_sequences.cpp carries the [slow] tag (CONVENTIONS.md 6): it gets the label slow, as
# the side files of tests/editor and tests/downloaded give it, so the test presets leave it out and the runs that
# take slow cases run it. doctest's discovery already registered every case; this side file runs after the
# module's label file. The time limit is its own too: 500 sequences of 40 steps take one and a half to three
# minutes in a Debug build on Windows, by how busy the machine is, and about five under ThreadSanitizer.
set(assetsTagLabelsFile "${CMAKE_CURRENT_BINARY_DIR}/conjure_assets_tests_tag_labels.cmake")
file(WRITE "${assetsTagLabelsFile}"
    "if(DEFINED conjure_assets_tests_TESTS)\n"
    "    foreach(entry IN LISTS conjure_assets_tests_TESTS)\n"
    "        if(entry MATCHES \"\\\\[slow\\\\]\")\n"
    "            set_tests_properties(\"\${entry}\" PROPERTIES LABELS \"unit;assets;slow\" TIMEOUT 1200)\n"
    "        endif()\n"
    "    endforeach()\n"
    "endif()\n"
)
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${assetsTagLabelsFile}")

# Every public header of the module must compile on its own (build-only check, part of ALL).
conjure_header_check(conjure_assets)
