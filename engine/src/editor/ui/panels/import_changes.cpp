#include "editor/ui/panels/import_changes.h"

#include "conjure/core/json/value.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <iterator>

namespace conjure::editor::ui {
    namespace {
        // A field can submit 5.0 for a stored 5. Compare integral values without rounding large integers to f64.
        [[nodiscard]] bool same_import_value(core::json::value left, core::json::value right) {
            if (!left.is_number() || !right.is_number() || (left.is_integer() && right.is_integer())) {
                return left == right;
            }
            if (!left.is_integer() && !right.is_integer()) {
                return left.as_f64() == right.as_f64();
            }
            const auto integer = left.is_integer() ? left : right;
            const auto real = left.is_integer() ? right : left;
            if (integer.as_i64() < 0) {
                return integer.as_i64() == real.as_i64();
            }
            const u64 number = integer.as_u64();
            return number == real.as_u64(~number);
        }

        [[nodiscard]] bool matches_import_base(
          std::string_view key,
          core::json::value value,
          const core::json::document &base,
          const core::json::document &defaults
        ) {
            const auto stored = base.root()[key];
            const auto fallback = defaults.root()[key];
            // Null removes an explicit override even if it equals this version's default.
            if (value.is_null()) {
                return stored.is_null();
            }
            return same_import_value(value, stored.is_null() ? fallback : stored);
        }
    }

    void import_changes::edit(
      assets::asset_id id,
      std::string_view key,
      const core::json::document &value,
      const core::json::document &base,
      const core::json::document &defaults
    ) {
        if (id.is_null() || key.empty()) {
            return;
        }
        auto file = std::ranges::find(mFiles, id, &file_changes::id);
        if (matches_import_base(key, value.root(), base, defaults)) {
            if (file != mFiles.end() && file->patch.erase(key)) {
                std::erase_if(file->history, [key](const change &step) { return step.key == key; });
                if (file->history.empty()) {
                    mFiles.erase(file);
                }
            }
            return;
        }
        if (file == mFiles.end()) {
            mFiles.push_back(file_changes{.id = id});
            file = std::prev(mFiles.end());
        }
        const auto previous = file->patch.root()[key];
        if (previous.is_valid() && same_import_value(previous, value.root())) {
            return;
        }
        file->history.push_back(change{.key = std::string(key), .value = value});
        file->patch.set(key, value);
    }

    void import_changes::rebase(
      assets::asset_id id,
      const core::json::document &base,
      const core::json::document &defaults
    ) {
        const auto file = std::ranges::find(mFiles, id, &file_changes::id);
        if (file == mFiles.end()) {
            return;
        }
        // Undo must stop at the new base on each row. Drop the matching step and any older steps of that row,
        // even when the person already chose another value after the one that has since arrived from outside.
        std::vector<std::string> resolved = {};
        for (const auto row : file->patch.root().members()) {
            const auto matches = [&](const change &step) {
                return step.key == row.key && matches_import_base(row.key, step.value.root(), base, defaults);
            };
            const auto match = std::find_if(file->history.rbegin(), file->history.rend(), matches);
            if (match == file->history.rend()) {
                continue;
            }
            const auto sameRow = [key = row.key](const change &step) { return step.key == key; };
            const auto end = match.base();
            file->history.erase(std::remove_if(file->history.begin(), end, sameRow), end);
            if (matches_import_base(row.key, row.item, base, defaults)) {
                resolved.emplace_back(row.key);
            }
        }
        for (const std::string &key : resolved) {
            file->patch.erase(key);
        }
        if (file->history.empty()) {
            mFiles.erase(file);
        }
    }

    bool import_changes::undo(assets::asset_id id) {
        const auto file = std::ranges::find(mFiles, id, &file_changes::id);
        if (file == mFiles.end()) {
            return false;
        }
        const std::string key = file->history.back().key;
        file->history.pop_back();
        if (file->history.empty()) {
            mFiles.erase(file);
            return true;
        }
        const auto sameRow = [&key](const change &step) { return step.key == key; };
        const auto previous = std::find_if(file->history.rbegin(), file->history.rend(), sameRow);
        if (previous == file->history.rend()) {
            file->patch.erase(key);
        } else {
            file->patch.set(key, previous->value);
        }
        return true;
    }

    void import_changes::revert(assets::asset_id id) {
        std::erase_if(mFiles, [id](const file_changes &file) { return file.id == id; });
    }

    void import_changes::clear() {
        mFiles.clear();
    }

    const core::json::document &import_changes::options(assets::asset_id id) const {
        const auto file = std::ranges::find(mFiles, id, &file_changes::id);
        return file == mFiles.end() ? mEmpty : file->patch;
    }

    std::vector<assets::asset_id> import_changes::pending() const {
        std::vector<assets::asset_id> files = {};
        files.reserve(mFiles.size());
        for (const auto &file : mFiles) {
            files.push_back(file.id);
        }
        return files;
    }
}
