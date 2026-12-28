#include "editor/ui/own_layouts.h"

#include "conjure/core/error.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <span>
#include <system_error>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        namespace json = core::json;
        namespace vfs = core::vfs;

        constexpr std::string_view LIBRARY = "layouts.json";
        constexpr usize MAX_LAYOUT_BYTES = 4 * 1024 * 1024;
        constexpr usize MAX_SPLITS = 24;

        [[nodiscard]] core::error layout_error(std::string_view message) {
            return core::error(core::error_code::IO_FAILURE, std::string(message));
        }

        [[nodiscard]] bool valid_label(std::string_view name) {
            return !name.empty() && core::str::is_valid_utf8(name) &&
              std::ranges::none_of(name, [](char c) { return static_cast<u8>(c) < 32 || c == 127; });
        }

        [[nodiscard]] core::status check_name(
          const std::vector<named_layout> &entries, std::string_view name, std::string_view except = {}
        ) {
            if (!valid_label(name) || core::str::trim(name, " ") != name) {
                return layout_error("Enter a name on one line.");
            }
            if (core::str::iequals(name, "Default") || std::ranges::any_of(entries, [=](const named_layout &entry) {
                return entry.id != except && core::str::iequals(entry.name, name);
            })) {
                return layout_error("There is already a layout with this name.");
            }
            return core::status::success();
        }

        [[nodiscard]] json::document encode_node(const layout_node &node) {
            if (node.children.size() == 2) {
                return json::object({
                  {"vertical", node.vertical}, {"share", node.share},
                  {"a", encode_node(node.children.front())}, {"b", encode_node(node.children.back())},
                });
            }
            auto tabs = json::document::array();
            for (const auto &tab : node.tabs) {
                tabs.push_back(json::object({{"panel", tab.name}, {"open", tab.open}}));
            }
            return json::object({{"front", node.front}, {"tabs", tabs}});
        }

        [[nodiscard]] std::string encode_layouts(const std::vector<named_layout> &entries) {
            auto list = json::document::array();
            for (const auto &entry : entries) {
                auto floating = json::document::array();
                for (const auto &group : entry.data.floating) {
                    floating.push_back(json::object({
                      {"x", group.x}, {"y", group.y}, {"w", group.w}, {"h", group.h},
                      {"tree", encode_node(group.tree)}
                    }));
                }
                list.push_back(json::object({
                  {"id", entry.id}, {"name", entry.name}, {"dock", encode_node(entry.data.dock)}, {"floats", floating}
                }));
            }
            return json::object({{"version", 1}, {"layouts", list}}).to_string();
        }

        [[nodiscard]] bool read_node(
          json::value raw, layout_node &node, std::set<std::string> &seen, usize depth = 0
        ) {
            if (!raw.is_object() || depth > MAX_SPLITS) {
                return false;
            }
            if (raw["tabs"].is_array()) {
                if (raw.size() != 2 || !raw["front"].is_string()) {
                    return false;
                }
                node.front = raw["front"].as_string();
                bool found = node.front.empty();
                for (const auto tab : raw["tabs"]) {
                    const auto name = tab["panel"].as_string();
                    if (tab.size() != 2 || !tab["open"].is_bool() || !valid_label(name) || !seen.emplace(name).second) {
                        return false;
                    }
                    node.tabs.push_back({std::string(name), tab["open"].as_bool()});
                    found = found || name == node.front;
                }
                return found;
            }
            node.share = raw["share"].as_f32();
            node.vertical = raw["vertical"].as_bool();
            if (raw.size() != 4 || !raw["vertical"].is_bool() || !(node.share > 0.0f && node.share < 1.0f)) {
                return false;
            }
            node.children.resize(2);
            return read_node(raw["a"], node.children.front(), seen, depth + 1) &&
              read_node(raw["b"], node.children.back(), seen, depth + 1);
        }

        [[nodiscard]] core::result<std::vector<named_layout>> decode_layouts(std::string_view bytes) {
            constexpr std::string_view BAD = "layouts.json is damaged or unsupported. The file has been kept.";
            if (bytes.size() > MAX_LAYOUT_BYTES) {
                return layout_error("layouts.json exceeds 4 MiB. The file has been kept.");
            }
            const auto document = json::document::parse(bytes);
            if (!document.has_value()) {
                return layout_error(BAD);
            }
            const auto root = document.value().root();
            if (root.size() != 2 || root["version"].as_u64() != 1 || !root["layouts"].is_array()) {
                return layout_error(BAD);
            }
            std::vector<named_layout> layouts = {};
            for (const auto raw : root["layouts"]) {
                named_layout entry = {};
                entry.id = raw["id"].as_string();
                entry.name = raw["name"].as_string();
                const auto id = core::uuid::parse(entry.id);
                std::set<std::string> seen = {};
                if (raw.size() != 4 || !id || id->is_null() || id->to_string() != entry.id ||
                    std::ranges::find(layouts, entry.id, &named_layout::id) != layouts.end() ||
                    !check_name(layouts, entry.name) || !read_node(raw["dock"], entry.data.dock, seen) ||
                    !raw["floats"].is_array()) {
                    return layout_error(BAD);
                }
                for (const auto group : raw["floats"]) {
                    floating_layout box = {};
                    box.x = group["x"].as_f32();
                    box.y = group["y"].as_f32();
                    box.w = group["w"].as_f32();
                    box.h = group["h"].as_f32();
                    if (group.size() != 5 || !group["x"].is_number() || !group["y"].is_number() ||
                        !std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.w) ||
                        !std::isfinite(box.h) || !(box.w > 0.0f && box.h > 0.0f) ||
                        !read_node(group["tree"], box.tree, seen)) {
                        return layout_error(BAD);
                    }
                    entry.data.floating.push_back(std::move(box));
                }
                if (seen.empty()) {
                    return layout_error(BAD);
                }
                layouts.push_back(std::move(entry));
            }
            return layouts;
        }

        // Empty success is reserved for verified absence. A zero-length file is damage.
        [[nodiscard]] core::result<std::string> read_layouts(const std::filesystem::path &directory) {
            const auto entry = vfs::native_kind_of(directory / LIBRARY);
            if (!entry && entry.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return std::string();
            }
            if (!entry || entry.value() != vfs::native_entry_kind::REGULAR_FILE) {
                return layout_error("Cannot open layouts.json. Check the file and its permissions.");
            }
            vfs::native_file_system files(directory, true);
            CONJURE_TRY_ASSIGN(const auto info, files.stat(LIBRARY));
            if (info.size == 0 || info.size > MAX_LAYOUT_BYTES) {
                return layout_error("layouts.json is empty or exceeds 4 MiB. The file has been kept.");
            }
            CONJURE_TRY_ASSIGN(const auto bytes, files.read_file(LIBRARY));
            if (bytes.empty()) {
                return layout_error("layouts.json was emptied. The file has been kept.");
            }
            return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }
    }

    const named_layout *own_layouts::find(std::string_view id) const {
        const auto entry = std::ranges::find(mEntries, id, &named_layout::id);
        return entry != mEntries.end() ? &*entry : nullptr;
    }

    core::status own_layouts::load(const std::filesystem::path &directory) {
        if (directory.empty() || (directory == mDirectory && !mError.empty())) {
            return layout_error(mError);
        }
        mDirectory = directory;
        mEntries.clear();
        mOriginal.clear();
        mChanged.clear();
        const auto bytes = read_layouts(directory);
        if (!bytes) {
            mError = bytes.get_error().message();
            return layout_error(mError);
        }
        if (!bytes.value().empty()) {
            auto decoded = decode_layouts(bytes.value());
            if (!decoded) {
                mError = decoded.get_error().message();
                return layout_error(mError);
            }
            mOriginal = bytes.value();
            mEntries = std::move(decoded).value();
        }
        mError.clear();
        return core::status::success();
    }

    std::vector<named_layout> own_layouts::take_changes() {
        std::vector<named_layout> replaced = {};
        if (mChanged.empty()) {
            return replaced;
        }
        if (auto decoded = decode_layouts(mChanged)) {
            replaced = std::exchange(mEntries, std::move(decoded).value());
            mOriginal = std::move(mChanged);
        }
        mChanged.clear();
        return replaced;
    }

    core::status own_layouts::save(std::string_view name, layout_snapshot data) {
        const auto replaced = take_changes();
        name = core::str::trim(name, " ");
        CONJURE_TRY(check_name(mEntries, name));
        auto next = mEntries;
        next.push_back({core::uuid::generate().to_string(), std::string(name), std::move(data)});
        return commit(std::move(next));
    }

    core::status own_layouts::update(std::string_view id, layout_snapshot data) {
        const auto replaced = take_changes();
        auto next = mEntries;
        const auto found = std::ranges::find(next, id, &named_layout::id);
        if (found == next.end()) {
            return layout_error("This layout is no longer available.");
        }
        found->data = std::move(data);
        return commit(std::move(next));
    }

    core::status own_layouts::rename(std::string_view id, std::string_view name) {
        const auto replaced = take_changes();
        name = core::str::trim(name, " ");
        CONJURE_TRY(check_name(mEntries, name, id));
        auto next = mEntries;
        const auto found = std::ranges::find(next, id, &named_layout::id);
        if (found == next.end()) {
            return layout_error("This layout is no longer available.");
        }
        found->name = name;
        return commit(std::move(next));
    }

    core::status own_layouts::remove(std::string_view id) {
        const auto replaced = take_changes();
        auto next = mEntries;
        if (std::erase_if(next, [id](const named_layout &entry) { return entry.id == id; }) == 0) {
            return layout_error("This layout is no longer available.");
        }
        return commit(std::move(next));
    }

    core::status own_layouts::commit(std::vector<named_layout> next) {
        if (!mError.empty()) {
            return layout_error(mError);
        }
        const auto encoded = encode_layouts(next);
        const auto checked = decode_layouts(encoded);
        if (!checked || checked.value() != next) {
            return layout_error("This layout could not be saved. Check the panels and the available space.");
        }
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(mDirectory), error);
        if (error) {
            return layout_error("Cannot create the folder for layouts.json.");
        }
        CONJURE_TRY_ASSIGN(auto lock, core::file_lock::try_acquire(
          mDirectory / "layouts.lock", core::file_lock_open::CREATE
        ));
        if (!lock.held()) {
            return layout_error("Another editor is saving layouts. Try again.");
        }
        const auto disk = read_layouts(mDirectory);
        if (disk && disk.value() != mOriginal && decode_layouts(disk.value())) {
            // A second editor saved a layout. This attempt was made without knowing it, so it is refused once.
            mChanged = disk.value();
            return layout_error("Another editor changed the layouts. Try again.");
        }
        if (!disk || disk.value() != mOriginal) {
            mError = "layouts.json changed or cannot be read. Reopen the editor before saving layouts.";
            return layout_error(mError);
        }
        const auto bytes = std::as_bytes(std::span(encoded));
        vfs::native_file_system files(mDirectory);
        if (mOriginal.empty()) {
            const auto stage = ".layouts-" + core::uuid::generate().to_string();
            CONJURE_TRY(files.write_file_atomic(stage, bytes));
            const auto moved = vfs::move_native_entry_below(mDirectory, stage, LIBRARY);
            if (!moved) {
                (void) files.remove(stage);
                return moved.get_error();
            }
        } else {
            CONJURE_TRY(files.write_file_atomic(LIBRARY, bytes));
        }
        mOriginal = encoded;
        mEntries = std::move(next);
        return core::status::success();
    }
}
