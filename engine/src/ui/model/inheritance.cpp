#include "inheritance.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace conjure::ui::detail {

    namespace {

        constexpr std::array<std::string_view, 4> INHERITANCE_OVERRIDE_MEMBERS = {"node", "prop", "value", "notes"};
        constexpr std::array<std::string_view, 4> INHERITANCE_ADD_MEMBERS = {"parent", "after", "node", "notes"};

        // What of an inherited member stays as its document says; only the default and the body may change.
        constexpr std::array<std::string_view, 15> INHERITANCE_FIXED_MEMBER = {
          "id", "name", "kind", "enum", "record", "row", "assetType", "direction", "maxBytes", "maxRows", "access",
          "params", "payload", "overridable", "completes"
        };
        constexpr std::array<std::string_view, 5> INHERITANCE_FIXED_NODE = {"id", "type", "name", "children", "use"};
        constexpr std::array<std::string_view, 3> INHERITANCE_REPEAT_MEMBERS = {"template", "bind", "virtual"};

        // The lists whose entries stand on a node, by "node" or by a trigger's "focused", and go with it.
        constexpr std::array<std::string_view, 4> INHERITANCE_NODE_LISTS = {
          "bindings", "routes", "visualStates", "timers"
        };
        // The members that name a node wherever they stand, and those whose value is the author's data.
        constexpr std::array<std::string_view, 6> INHERITANCE_NODE_MEMBERS = {
          "node", "into", "focused", "track", "defaultFocus", "passInside"
        };
        constexpr std::array<std::string_view, 6> INHERITANCE_DATA_MEMBERS = {
          "default", "value", "args", "set", "bind", "testValues"
        };

        [[nodiscard]] std::string_view inheritance_text(yyjson_val *value) noexcept {
            return yyjson_is_str(value) ? std::string_view(yyjson_get_str(value), yyjson_get_len(value))
                                        : std::string_view();
        }

        // Whether a member names a node: "anchor" does in a popup and not in a layout.
        [[nodiscard]] bool inheritance_names_node(std::string_view parent, std::string_view name) noexcept {
            return std::find(INHERITANCE_NODE_MEMBERS.begin(), INHERITANCE_NODE_MEMBERS.end(), name) !=
              INHERITANCE_NODE_MEMBERS.end() || parent == "nav" || (parent == "popup" && name == "anchor") ||
              (parent == "focusScope" && name == "default") || (parent == "drag" && name == "target");
        }

        [[nodiscard]] std::string_view inheritance_mount(std::string_view path) noexcept {
            return path.substr(0, path.find("://"));
        }

        // An object's key of that name, or nullptr.
        [[nodiscard]] yyjson_val *inheritance_key_of(yyjson_val *object, std::string_view name) noexcept {
            yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
            while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                if (inheritance_text(key) == name) {
                    return key;
                }
            }
            return nullptr;
        }

        template <typename Range>
        [[nodiscard]] bool inheritance_holds(const Range &range, std::string_view name) noexcept {
            return std::find(std::begin(range), std::end(range), name) != std::end(range);
        }

        // A value's type and its length in one word, as yyjson keeps them.
        [[nodiscard]] constexpr u64 inheritance_tag(u8 type, usize length) noexcept {
            return (static_cast<u64>(length) << YYJSON_TAG_BIT) | type;
        }

        [[nodiscard]] yyjson_val inheritance_key(std::string_view name) noexcept {
            yyjson_val key = {};
            key.tag = inheritance_tag(YYJSON_TYPE_STR, name.size());
            key.uni.str = name.data();
            return key;
        }

        // Reports each name an object has twice: the merged tree would have it once.
        void inheritance_check_repeats(json_reader &reader, yyjson_val *object, const std::string &pointer) {
            std::unordered_set<std::string_view> names = {};
            yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
            while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                const std::string_view name = inheritance_text(key);
                if (!names.insert(name).second) {
                    const std::string message = std::format("'{}' appears twice", name);
                    reader.fail("UI_SCHEMA", pointer + "/" + pointer_token(name), reader.line_of(key, 1), message);
                }
            }
        }

        /*---------------------------------------------------------------------------*/
        // The tree being put together

        // A value of a document, or a container whose entries may come from several.
        struct draft {
            struct entry {
                yyjson_val key = {};                    // an object's; it points into the text it was read from
                std::unique_ptr<draft> value = nullptr;
            };

            yyjson_val *raw = nullptr;                  // null for an object made here
            std::string origin = {};                    // its pointer in its own document
            u32 line = 0;                               // where it starts there; 0 while it stands where it was read
            std::vector<entry> entries = {};            // while 'open'
            bool open = false;
            bool array = false;

            [[nodiscard]] static std::unique_ptr<draft> of(yyjson_val *value, std::string where, u32 line = 0) {
                auto made = std::make_unique<draft>();
                made->raw = value;
                made->origin = std::move(where);
                made->line = line;
                made->array = yyjson_is_arr(value);
                return made;
            }

            [[nodiscard]] bool is_object() const noexcept {
                return !array && (raw == nullptr || yyjson_is_obj(raw));
            }

            // Gives a container its entries, so that they can change. No effect on another value.
            void expand() {
                if (open || raw == nullptr) {
                    open = true;
                    return;
                }
                if (array) {
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(raw);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        entries.push_back(entry{.value = of(item, std::format("{}/{}", origin, entries.size()))});
                    }
                } else if (yyjson_is_obj(raw)) {
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(raw);
                    while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                        const std::string where = std::format("{}/{}", origin, pointer_token(inheritance_text(key)));
                        entries.push_back(entry{.key = *key, .value = of(yyjson_obj_iter_get_val(key), where)});
                    }
                }
                open = true;
            }

            // An object's member, or nullptr.
            [[nodiscard]] draft *find(std::string_view name) {
                if (!is_object()) {
                    return nullptr;
                }
                expand();
                const auto named = [name](entry &each) { return inheritance_text(&each.key) == name; };
                const auto found = std::find_if(entries.begin(), entries.end(), named);
                return found != entries.end() ? found->value.get() : nullptr;
            }

            // Sets an object's member, with the key that says where the value is written.
            draft *set(const yyjson_val &key, std::unique_ptr<draft> value) {
                expand();
                yyjson_val wanted = key;
                const std::string_view name = inheritance_text(&wanted);
                const auto named = [name](entry &each) { return inheritance_text(&each.key) == name; };
                auto found = std::find_if(entries.begin(), entries.end(), named);
                if (found == entries.end()) {
                    entries.emplace_back();
                    found = entries.end() - 1;
                }
                found->key = key;
                found->value = std::move(value);
                return found->value.get();
            }

            void drop(std::string_view name) {
                expand();
                std::erase_if(entries, [name](entry &each) { return inheritance_text(&each.key) == name; });
            }
        };

        // Writes a draft as yyjson lays an immutable tree out: a container, then its values one after another.
        class draft_writer {
            private:
                const json_reader &mReader;
                merged_document mOut = {};

            public:
                explicit draft_writer(const json_reader &reader) noexcept :
                    mReader(reader) {}

            public:
                [[nodiscard]] merged_document write(const draft &root) {
                    write_value(root, "");
                    return std::move(mOut);
                }

            private:
                void write_value(const draft &value, const std::string &pointer) {
                    if (value.raw != nullptr) {     // a container with other entries still stands in its own text
                        const usize source = mReader.source_of(value.raw);
                        if (mOut.segments.empty() || mOut.segments.back().source != source) {
                            mOut.segments.push_back({.first = mOut.values.size(), .source = source});
                        }
                    }
                    if (!value.open) {
                        mOut.values.insert(mOut.values.end(), value.raw, unsafe_yyjson_get_next(value.raw));
                        return;
                    }
                    const usize start = mOut.values.size();
                    mOut.values.emplace_back();
                    for (usize index = 0; index < value.entries.size(); ++index) {
                        const draft::entry &each = value.entries[index];
                        yyjson_val key = each.key;
                        const std::string token =
                          value.array ? std::to_string(index) : pointer_token(inheritance_text(&key));
                        if (!value.array) {
                            mOut.values.push_back(key);
                        }
                        const std::string here = pointer + "/" + token;
                        if (each.value->origin != value.origin + "/" + token) {
                            mOut.grafts.push_back(
                              {.merged = here, .origin = each.value->origin, .line = each.value->line}
                            );
                        }
                        write_value(*each.value, here);
                    }
                    yyjson_val &container = mOut.values[start];
                    container.tag = value.array ? inheritance_tag(YYJSON_TYPE_ARR, value.entries.size())
                                                : inheritance_tag(YYJSON_TYPE_OBJ, value.entries.size());
                    container.uni.ofs = (mOut.values.size() - start) * sizeof(yyjson_val);
                }
        };

        /*---------------------------------------------------------------------------*/
        // One level applied to those above it

        class level_merger {
            private:
                json_reader &mReader;
                draft &mTree;
                std::vector<ui_diagnostic> &mWarnings;
                yyjson_val *mDelta = nullptr;
                bool mOwn = false;                              // the document itself, whose problems are reported
                bool mScripted = false;                         // the delta has a "script" of its own
                std::unordered_map<u32, draft *> mNodes = {};   // by qualified id

                // A repeat whose template this level has replaced.
                struct replaced_repeat {
                    u32 node = 0;
                    std::string pointer = {};
                    u32 line = 0;
                };
                std::vector<replaced_repeat> mReplaced = {};
                std::unordered_map<u32, usize> mGone = {};      // each node that went, and its place in 'mReplaced'

            public:
                level_merger(
                  json_reader &reader,
                  draft &tree,
                  yyjson_val *delta,
                  bool own,
                  std::vector<ui_diagnostic> &warnings
                ) :
                    mReader(reader),
                    mTree(tree),
                    mWarnings(warnings),
                    mDelta(delta),
                    mOwn(own),
                    mScripted(yyjson_obj_get(delta, "script") != nullptr) {}

            public:
                void merge() {
                    if (draft *root = mTree.find("root")) {
                        index_nodes(*root);
                    }
                    // A replaced template first, while the tree holds only what is inherited: what the document itself
                    // says of a node that goes with it is then said of no node.
                    each_item("overrides", false, [this](yyjson_val *item, const std::string &pointer, u32 line) {
                        if (is_repeat_override(item)) {
                            override_node(item, pointer, line);
                        }
                    });
                    drop_other_frame(mTree, mDelta);
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(mDelta);
                    while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                        merge_member(key, yyjson_obj_iter_get_val(key));
                    }
                    // Once every list is whole: an override may name a member or a node, and shadow a binding.
                    each_item("memberOverrides", true, [this](yyjson_val *item, const std::string &pointer, u32 line) {
                        override_member(item, pointer, line);
                    });
                    each_item("overrides", true, [this](yyjson_val *item, const std::string &pointer, u32 line) {
                        if (!is_repeat_override(item)) {
                            override_node(item, pointer, line);
                        }
                    });
                    each_item("add", true, [this](yyjson_val *item, const std::string &pointer, u32 line) {
                        add_node(item, pointer, line);
                    });
                    // What still names a node that went, once this level has said what it changes.
                    if (mOwn && !mGone.empty()) {
                        report_gone(mTree, {}, {});
                    }
                }

            private:
                void fail(std::string_view code, std::string pointer, u32 line, std::string message) {
                    if (mOwn) {     // a base's problems were reported as the base's
                        mReader.fail(code, std::move(pointer), line, std::move(message));
                    }
                }

                void warn(std::string_view code, std::string pointer, u32 line, std::string message) {
                    if (mOwn) {
                        mWarnings.push_back(ui_diagnostic{
                          .code = std::string(code),
                          .file = {},
                          .pointer = std::move(pointer),
                          .line = line,
                          .message = std::move(message),
                        });
                    }
                }

                // 'report' says whether this pass tells what is no list and no entry.
                template <typename Read>
                void each_item(std::string_view name, bool report, Read read) {
                    yyjson_val *list = yyjson_obj_getn(mDelta, name.data(), name.size());
                    if (list == nullptr) {
                        return;
                    }
                    const std::string pointer = "/" + std::string(name);
                    const u32 line = line_of_member(name);
                    if (!yyjson_is_arr(list)) {
                        if (report) {
                            fail("UI_SCHEMA", pointer, line, std::format("\"{}\" must be an array", name));
                        }
                        return;
                    }
                    usize index = 0;
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(list);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        const std::string at = std::format("{}/{}", pointer, index++);
                        if (yyjson_is_obj(item)) {
                            read(item, at, line);
                        } else if (report) {
                            fail("UI_SCHEMA", at, line, "an entry must be a JSON object");
                        }
                    }
                }

                [[nodiscard]] u32 line_of_member(std::string_view name) const noexcept {
                    return mReader.line_of(inheritance_key_of(mDelta, name), 1);
                }

                void check_repeats(yyjson_val *object, const std::string &pointer) {
                    if (mOwn) {
                        inheritance_check_repeats(mReader, object, pointer);
                    }
                }

                // Calls visit(id, node) for 'node' and every node under it, in its children and its row template.
                template <typename Visit>
                void each_node(draft &node, const Visit &visit) {
                    if (!node.is_object()) {
                        return;
                    }
                    if (const draft *id = node.find("id")) {
                        if (const std::optional<u32> number = mReader.read_id_value(id->raw)) {
                            visit(*number, node);
                        }
                    }
                    if (draft *children = node.find("children"); children != nullptr && children->array) {
                        children->expand();
                        for (const draft::entry &child : children->entries) {
                            each_node(*child.value, visit);
                        }
                    }
                    if (draft *repeat = node.find("repeat"); repeat != nullptr && repeat->is_object()) {
                        if (draft *row = repeat->find("template"); row != nullptr) {
                            each_node(*row, visit);
                        }
                    }
                }

                void index_nodes(draft &node) {
                    each_node(node, [this](u32 id, draft &each) { mNodes.try_emplace(id, &each); });
                }

                void merge_member(yyjson_val *key, yyjson_val *value) {
                    const std::string_view name = inheritance_text(key);
                    constexpr std::array<std::string_view, 4> DELTA = {
                      "extends", "overrides", "add", "memberOverrides"
                    };
                    if (inheritance_holds(DELTA, name)) {
                        return;
                    }
                    const std::string pointer = "/" + pointer_token(name);
                    if (name == "root") {
                        const std::string message = "a document that extends another adds its nodes with \"add\"";
                        fail("UI_SCHEMA", pointer, mReader.line_of(key, 1), message);
                    } else if (name == "bindings" && yyjson_is_arr(value)) {
                        merge_bindings(key, value);
                    } else if (name == "profiles" && yyjson_is_arr(value)) {
                        merge_profiles(key, value);
                    } else if (yyjson_is_obj(value) && (name == "contract" || name == "members")) {
                        check_repeats(value, pointer);
                        check_script_bodies(value, pointer);
                        draft *inherited = mTree.find(name);
                        if (inherited == nullptr || !inherited->is_object()) {
                            mTree.set(*key, draft::of(value, pointer, mReader.line_of(key, 1)));
                            return;
                        }
                        yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
                        while (yyjson_val *member = yyjson_obj_iter_next(&iterator)) {
                            const std::string at = pointer + "/" + pointer_token(inheritance_text(member));
                            append_or_set(*inherited, member, yyjson_obj_iter_get_val(member), at);
                        }
                    } else {
                        append_or_set(mTree, key, value, pointer);
                    }
                }

                // One shape bounds a root: the frame of 'own', in either form, takes the place of the inherited one.
                static void drop_other_frame(draft &inherited, yyjson_val *own) {
                    if (yyjson_obj_get(own, "aspect") != nullptr || yyjson_obj_get(own, "maxAspect") != nullptr) {
                        inherited.drop("aspect");
                        inherited.drop("maxAspect");
                    }
                }

                // A script class sees the members of its own document and of those above it, so a "SCRIPT" body needs
                // a class at the level that writes it (18.5).
                void check_script_body(yyjson_val *body, const std::string &pointer, u32 line) {
                    if (!mScripted && inheritance_text(body) == "SCRIPT") {
                        const std::string message =
                          "a function's \"body\" is a list of actions, or \"SCRIPT\" in a document with a \"script\"";
                        fail("UI_SCHEMA", pointer, line, message);
                    }
                }

                void check_script_bodies(yyjson_val *members, const std::string &pointer) {
                    usize index = 0;
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(yyjson_obj_get(members, "functions"));
                    while (yyjson_val *function = yyjson_arr_iter_next(&iterator)) {
                        const u32 line = mReader.line_of(inheritance_key_of(function, "body"), 1);
                        const std::string at = std::format("{}/functions/{}/body", pointer, index++);
                        check_script_body(yyjson_obj_get(function, "body"), at, line);
                    }
                }

                // A list goes after the inherited one; anything else takes the inherited one's place.
                void append_or_set(draft &object, yyjson_val *key, yyjson_val *value, const std::string &pointer) {
                    draft *inherited = object.find(inheritance_text(key));
                    const u32 line = mReader.line_of(key, 1);
                    if (inherited == nullptr || !inherited->array || !yyjson_is_arr(value)) {
                        object.set(*key, draft::of(value, pointer, line));
                        return;
                    }
                    inherited->expand();
                    usize index = 0;
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        const std::string at = std::format("{}/{}", pointer, index++);
                        inherited->entries.push_back(draft::entry{.value = draft::of(item, at, line_in(item, line))});
                    }
                }

                /*---------------------------------------------------------------------------*/
                // Bindings and profiles

                // Whether a binding, a route or another entry with a "node" is on that node.
                [[nodiscard]] bool stands_on(draft &entry, u32 node) {
                    const draft *on = entry.find("node");
                    return on != nullptr && on->raw != nullptr && mReader.read_id_value(on->raw) == node;
                }

                [[nodiscard]] static std::string_view text_of(draft &entry, std::string_view name) {
                    const draft *value = entry.find(name);
                    return value != nullptr && value->raw != nullptr ? inheritance_text(value->raw)
                                                                     : std::string_view();
                }

                void merge_bindings(yyjson_val *key, yyjson_val *value) {
                    draft *bindings = mTree.find("bindings");
                    if (bindings == nullptr || !bindings->array) {
                        bindings = mTree.set(*key, draft::of(value, "/bindings", mReader.line_of(key, 1)));
                        bindings->expand();
                        bindings->entries.clear();
                    }
                    bindings->expand();
                    const usize inherited = bindings->entries.size();
                    std::vector<bool> replaced(inherited, false);
                    usize index = 0;
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        const std::string at = std::format("/bindings/{}", index++);
                        const std::optional<u32> node = mReader.read_id_value(yyjson_obj_get(item, "node"));
                        const std::string_view prop = inheritance_text(yyjson_obj_get(item, "prop"));
                        bool found = false;
                        for (usize place = 0; node && place < inherited; ++place) {
                            draft &entry = *bindings->entries[place].value;
                            if (!prop.empty() && stands_on(entry, *node) && text_of(entry, "prop") == prop) {
                                replaced[place] = true;
                                found = true;
                            }
                        }
                        if (!yyjson_is_null(yyjson_obj_get(item, "source"))) {
                            const u32 line = line_in(item, line_of_member("bindings"));
                            bindings->entries.push_back(draft::entry{.value = draft::of(item, at, line)});
                        } else if (!found) {
                            const u32 line = line_in(item, line_of_member("bindings"));
                            const std::string message =
                              "\"source\": null removes an inherited binding, and none is on this property";
                            fail("UI_EXTENDS_TARGET_MISSING", at, line, message);
                        }
                    }
                    usize place = 0;
                    std::erase_if(bindings->entries, [&replaced, &place](const draft::entry &) {
                        const usize at = place++;
                        return at < replaced.size() && replaced[at];
                    });
                }

                // The sets of one profile are one: per node and property the derived entry wins (16.6).
                void merge_profiles(yyjson_val *key, yyjson_val *value) {
                    draft *profiles = mTree.find("profiles");
                    if (profiles == nullptr || !profiles->array) {
                        mTree.set(*key, draft::of(value, "/profiles", mReader.line_of(key, 1)));
                        return;
                    }
                    profiles->expand();
                    const usize inherited = profiles->entries.size();
                    usize index = 0;
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        const std::string at = std::format("/profiles/{}", index++);
                        const std::string_view name = inheritance_text(yyjson_obj_get(item, "profile"));
                        draft *same = nullptr;
                        for (usize place = 0; place < inherited && !name.empty(); ++place) {
                            draft &entry = *profiles->entries[place].value;
                            same = text_of(entry, "profile") == name ? &entry : same;
                        }
                        if (same == nullptr) {
                            const u32 line = line_in(item, line_of_member("profiles"));
                            profiles->entries.push_back(draft::entry{.value = draft::of(item, at, line)});
                            continue;
                        }
                        check_repeats(item, at);
                        drop_other_frame(*same, item);
                        yyjson_obj_iter members = yyjson_obj_iter_with(item);
                        while (yyjson_val *member = yyjson_obj_iter_next(&members)) {
                            yyjson_val *entry = yyjson_obj_iter_get_val(member);
                            const std::string here = at + "/" + pointer_token(inheritance_text(member));
                            if (draft *set = same->find("set");
                                inheritance_text(member) == "set" && set != nullptr && set->array) {
                                drop_replaced(*set, entry);
                            }
                            append_or_set(*same, member, entry, here);
                        }
                    }
                }

                // Takes the inherited entries out of a profile's "set" that the derived list has too.
                void drop_replaced(draft &set, yyjson_val *entries) {
                    set.expand();
                    yyjson_arr_iter iterator = yyjson_arr_iter_with(entries);
                    while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                        const std::optional<u32> node = mReader.read_id_value(yyjson_obj_get(item, "node"));
                        const std::string_view prop = inheritance_text(yyjson_obj_get(item, "prop"));
                        std::erase_if(set.entries, [this, &node, prop](const draft::entry &each) {
                            return node && stands_on(*each.value, *node) && text_of(*each.value, "prop") == prop;
                        });
                    }
                }

                /*---------------------------------------------------------------------------*/
                // Overrides

                [[nodiscard]] u32 line_in(yyjson_val *object, u32 fallback) const noexcept {
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
                    return mReader.line_of(yyjson_obj_iter_next(&iterator), fallback);
                }

                // The inherited node an entry's member names; nullptr after reporting that there is none.
                [[nodiscard]] draft *find_node(
                  std::span<const json_member> members,
                  std::string_view name,
                  const std::string &pointer,
                  u32 line
                ) {
                    const json_member *member = find_member(members, name);
                    const std::optional<u32> id =
                      member != nullptr ? mReader.read_id_value(member->value) : std::nullopt;
                    if (!id) {
                        const std::string message =
                          std::format("\"{}\" must name an inherited node, as \"^3\" does", name);
                        fail("UI_SCHEMA", pointer + "/" + std::string(name), line, message);
                        return nullptr;
                    }
                    const auto found = mNodes.find(*id);
                    if (found == mNodes.end()) {
                        const std::string message = "the documents this one extends have no such node";
                        const u32 at = mReader.line_of(member->key, line);
                        fail("UI_EXTENDS_TARGET_MISSING", pointer + "/" + std::string(name), at, message);
                        return nullptr;
                    }
                    return found->second;
                }

                void override_node(yyjson_val *item, const std::string &pointer, u32 line) {
                    const std::vector<json_member> members =
                      mReader.members(item, pointer, INHERITANCE_OVERRIDE_MEMBERS, {}, "an override");
                    line = members.empty() ? line : mReader.line_of(members.front().key, line);
                    const u32 valueLine = mReader.line_of(inheritance_key_of(item, "value"), line);
                    const json_member *prop = find_member(members, "prop");
                    const json_member *value = find_member(members, "value");
                    if (prop == nullptr || value == nullptr || inheritance_text(prop->value).empty()) {
                        const std::string message = "an override needs a \"node\", a \"prop\" and a \"value\"";
                        fail("UI_SCHEMA", pointer, line, message);
                        return;
                    }
                    draft *node = find_node(members, "node", pointer, line);
                    if (node == nullptr) {
                        return;
                    }
                    const std::string_view path = inheritance_text(prop->value);
                    const std::string_view first = path.substr(0, path.find('.'));
                    const u32 propLine = mReader.line_of(prop->key, line);
                    if (inheritance_holds(INHERITANCE_FIXED_NODE, first)) {
                        const std::string message = std::format("\"{}\" of an inherited node stays as it is", first);
                        fail("UI_EXTENDS_NOT_OVERRIDABLE", pointer + "/prop", propLine, message);
                        return;
                    }
                    if (first == "repeat") {
                        const std::optional<u32> id = mReader.read_id_value(find_member(members, "node")->value);
                        override_repeat(*node, *id, path, *value, pointer, valueLine);
                        return;
                    }
                    warn_shadowed(*node, path, pointer, propLine);
                    draft *object = node;
                    std::string_view rest = path;
                    for (usize dot = rest.find('.'); dot != std::string_view::npos; dot = rest.find('.')) {
                        const std::string_view segment = rest.substr(0, dot);
                        draft *next = object->find(segment);
                        if (next == nullptr) {
                            // An object nobody wrote yet; its key is the segment, where the override says it.
                            auto made = std::make_unique<draft>();
                            made->origin = pointer + "/value";
                            made->line = valueLine;
                            made->open = true;
                            next = object->set(inheritance_key(segment), std::move(made));
                        } else if (!next->is_object()) {
                            const std::string message = std::format("\"{}\" of this node has no members", segment);
                            fail("UI_SCHEMA", pointer + "/prop", propLine, message);
                            return;
                        }
                        object = next;
                        rest = rest.substr(dot + 1);
                    }
                    object->set(inheritance_key(rest), draft::of(value->value, pointer + "/value", valueLine));
                }

                void warn_shadowed(draft &node, std::string_view path, const std::string &pointer, u32 line) {
                    draft *bindings = mTree.find("bindings");
                    const draft *id = node.find("id");
                    const std::optional<u32> number = id != nullptr ? mReader.read_id_value(id->raw) : std::nullopt;
                    if (bindings == nullptr || !bindings->array || !number) {
                        return;
                    }
                    bindings->expand();
                    for (const draft::entry &each : bindings->entries) {
                        const std::string_view bound = text_of(*each.value, "prop");
                        const bool same = bound == path || (bound.starts_with(path) && bound[path.size()] == '.');
                        if (same && stands_on(*each.value, *number)) {
                            const std::string message =
                              std::format("a binding writes \"{}\", so this value never shows", bound);
                            warn("UI_EXTENDS_OVERRIDE_SHADOWED", pointer + "/prop", line, message);
                            return;
                        }
                    }
                }

                // A repeat takes another template with its bind map and its extent; its rows stay (D130).
                void override_repeat(
                  draft &node,
                  u32 id,
                  std::string_view path,
                  const json_member &value,
                  const std::string &pointer,
                  u32 line
                ) {
                    draft *repeat = node.find("repeat");
                    const bool whole = path == "repeat" && yyjson_is_obj(value.value) &&
                      yyjson_obj_get(value.value, "template") != nullptr;
                    bool known = true;
                    yyjson_obj_iter iterator = yyjson_obj_iter_with(value.value);
                    while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                        known = known && inheritance_holds(INHERITANCE_REPEAT_MEMBERS, inheritance_text(key));
                    }
                    yyjson_val *window = yyjson_obj_get(value.value, "virtual");
                    const bool extent = window == nullptr ||
                      (yyjson_is_obj(window) && yyjson_obj_size(window) == 1 &&
                       yyjson_obj_get(window, "extent") != nullptr);
                    if (repeat == nullptr || !repeat->is_object() || !whole || !known || !extent) {
                        const std::string message =
                          "an inherited repeat changes its \"template\", with its \"bind\" and its \"virtual\" extent, "
                          "in one value; its \"source\" and \"key\" stay";
                        fail("UI_REPEAT_OVERRIDE", pointer + "/value", line, message);
                        return;
                    }
                    check_repeats(value.value, pointer + "/value");
                    std::unordered_set<u32> gone = {};
                    if (draft *row = repeat->find("template")) {
                        each_node(*row, [&gone](u32 each, draft &) { gone.insert(each); });
                    }
                    repeat->drop("template");
                    repeat->drop("bind");       // it named the old template's members
                    forget_nodes(gone);
                    for (const u32 each : gone) {
                        mGone.emplace(each, mReplaced.size());
                    }
                    mReplaced.push_back({.node = id, .pointer = pointer, .line = line});
                    iterator = yyjson_obj_iter_with(value.value);
                    while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                        const std::string_view name = inheritance_text(key);
                        const std::string at = pointer + "/value/" + std::string(name);
                        yyjson_val *member = yyjson_obj_iter_get_val(key);
                        const u32 memberLine = mReader.line_of(key, line);
                        draft *inherited = name == "virtual" ? repeat->find(name) : nullptr;
                        if (inherited != nullptr && inherited->is_object()) {
                            const yyjson_val *extentKey = inheritance_key_of(member, "extent");
                            yyjson_val *size = yyjson_obj_get(member, "extent");
                            inherited->set(*extentKey, draft::of(size, at + "/extent", memberLine));
                        } else {
                            repeat->set(*key, draft::of(member, at, memberLine));
                        }
                    }
                }

                [[nodiscard]] static bool is_repeat_override(yyjson_val *item) noexcept {
                    const std::string_view path = inheritance_text(yyjson_obj_get(item, "prop"));
                    return path.substr(0, path.find('.')) == "repeat";
                }

                // Whether an entry, or what sets it off, is on one of the nodes.
                [[nodiscard]] bool stands_on_gone(draft &entry, const std::unordered_set<u32> &gone) {
                    for (const std::string_view name : {std::string_view("node"), std::string_view("focused")}) {
                        const draft *node = entry.find(name);
                        const std::optional<u32> id = node != nullptr ? mReader.read_id_value(node->raw) : std::nullopt;
                        if (id && gone.contains(*id)) {
                            return true;
                        }
                    }
                    return false;
                }

                // What is inherited on the nodes of a template that is replaced goes with them. Another reference to
                // one stays, and the document changes it or the override is refused (report_gone).
                void forget_nodes(const std::unordered_set<u32> &gone) {
                    for (const u32 id : gone) {
                        mNodes.erase(id);
                    }
                    for (const replaced_repeat &earlier : mReplaced) {
                        if (gone.contains(earlier.node)) {
                            const std::string message = "another override replaces the template this node is in";
                            fail("UI_EXTENDS_TARGET_MISSING", earlier.pointer + "/node", earlier.line, message);
                        }
                    }
                    const auto drop = [this, &gone](draft *list, std::string_view trigger) {
                        if (list == nullptr || !list->array) {
                            return;
                        }
                        list->expand();
                        std::erase_if(list->entries, [this, &gone, trigger](draft::entry &each) {
                            draft *on = trigger.empty() ? each.value.get() : each.value->find(trigger);
                            return on != nullptr && stands_on_gone(*on, gone);
                        });
                    };
                    for (const std::string_view name : INHERITANCE_NODE_LISTS) {
                        drop(mTree.find(name), {});
                    }
                    drop(mTree.find("reactions"), "on");
                    if (draft *profiles = mTree.find("profiles"); profiles != nullptr && profiles->array) {
                        profiles->expand();
                        for (const draft::entry &profile : profiles->entries) {
                            drop(profile.value->find("set"), {});
                        }
                    }
                }

                // Reports each reference to a node that went in what is inherited. The document's own are the reader's
                // to report, as those to any node that is not there.
                void report_gone(const draft &value, std::string_view parent, std::string_view name) {
                    if (!value.open) {
                        report_gone(value.raw, value.origin, parent, name);
                        return;
                    }
                    for (const draft::entry &each : value.entries) {
                        yyjson_val key = each.key;
                        const std::string_view own = value.array ? name : inheritance_text(&key);
                        if (value.array || !holds_data(name, own)) {
                            report_gone(*each.value, value.array ? parent : name, own);
                        }
                    }
                }

                void report_gone(
                  yyjson_val *value,
                  const std::string &origin,
                  std::string_view parent,
                  std::string_view name
                ) {
                    if (yyjson_is_arr(value)) {
                        usize index = 0;
                        yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
                        while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                            report_gone(item, std::format("{}/{}", origin, index++), parent, name);
                        }
                        return;
                    }
                    if (yyjson_is_obj(value)) {
                        yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
                        while (yyjson_val *key = yyjson_obj_iter_next(&iterator)) {
                            const std::string_view own = inheritance_text(key);
                            if (!holds_data(name, own)) {
                                const std::string where = origin + "/" + pointer_token(own);
                                report_gone(yyjson_obj_iter_get_val(key), where, name, own);
                            }
                        }
                        return;
                    }
                    const std::optional<u32> id =
                      inheritance_names_node(parent, name) ? mReader.read_id_value(value) : std::nullopt;
                    const auto gone = id ? mGone.find(*id) : mGone.end();
                    if (gone == mGone.end() || mReader.source_of(value) == mReader.source_of(mDelta)) {
                        return;
                    }
                    const replaced_repeat &replaced = mReplaced[gone->second];
                    const std::string message = std::format(
                      "{} still names node {} of the replaced template, at '{}'",
                      mReader.file_of(value),
                      *id % DOCUMENT_ID_LIMIT,
                      origin
                    );
                    fail("UI_REPEAT_OVERRIDE", replaced.pointer + "/value", replaced.line, message);
                }

                // Whether an object's member is the author's data, where no value names a node.
                [[nodiscard]] static bool holds_data(std::string_view object, std::string_view member) noexcept {
                    return inheritance_holds(INHERITANCE_DATA_MEMBERS, member) &&
                      !inheritance_names_node(object, member);
                }

                void override_member(yyjson_val *item, const std::string &pointer, u32 line) {
                    std::vector<std::string_view> known = {"member", "default", "body", "notes"};
                    known.insert(known.end(), INHERITANCE_FIXED_MEMBER.begin(), INHERITANCE_FIXED_MEMBER.end());
                    const std::vector<json_member> members =
                      mReader.members(item, pointer, known, {}, "a member's override");
                    line = members.empty() ? line : mReader.line_of(members.front().key, line);
                    for (const json_member &member : members) {
                        if (inheritance_holds(INHERITANCE_FIXED_MEMBER, member.name)) {
                            const std::string at = pointer + "/" + std::string(member.name);
                            const std::string message =
                              std::format("\"{}\" of an inherited member stays as it is", member.name);
                            fail("UI_EXTENDS_NOT_OVERRIDABLE", at, mReader.line_of(member.key, line), message);
                            return;
                        }
                    }
                    const json_member *named = find_member(members, "member");
                    const std::optional<u32> id = named != nullptr ? mReader.read_id_value(named->value) : std::nullopt;
                    const json_member *value = find_member(members, "default");
                    const json_member *body = find_member(members, "body");
                    if (!id || (value == nullptr) == (body == nullptr)) {
                        const std::string message =
                          "a member's override needs a \"member\", as \"^2\", and a \"default\" or a \"body\"";
                        fail("UI_SCHEMA", pointer, line, message);
                        return;
                    }
                    draft *property = find_listed("properties", *id);
                    draft *function = find_listed("functions", *id);
                    draft *found = property != nullptr ? property : function;
                    const u32 memberLine = mReader.line_of(named->key, line);
                    if (found == nullptr && find_listed("events", *id) == nullptr) {
                        const std::string message = "the documents this one extends have no such member";
                        fail("UI_EXTENDS_TARGET_MISSING", pointer + "/member", memberLine, message);
                    } else if (found != nullptr && is_private(*found)) {
                        const std::string message = std::format(
                          "'{}' is PRIVATE to {}, so no other document names it",
                          text_of(*found, "name"),
                          mReader.file_at(*id / DOCUMENT_ID_LIMIT)
                        );
                        fail("UI_ACCESS_DENIED", pointer + "/member", memberLine, message);
                    } else if (value != nullptr && property != nullptr) {
                        const u32 at = mReader.line_of(value->key, line);
                        property->set(*value->key, draft::of(value->value, pointer + "/default", at));
                    } else if (body != nullptr && function != nullptr && is_overridable(*function)) {
                        const u32 at = mReader.line_of(body->key, line);
                        check_script_body(body->value, pointer + "/body", at);
                        function->set(*body->key, draft::of(body->value, pointer + "/body", at));
                    } else {
                        const std::string message = value != nullptr
                          ? "only a property has a \"default\""
                          : "only a function marked \"overridable\" takes another \"body\"";
                        fail("UI_EXTENDS_NOT_OVERRIDABLE", pointer + "/member", memberLine, message);
                    }
                }

                // A property or a function of "members" is PRIVATE unless it says otherwise. The contract's are not.
                [[nodiscard]] bool is_private(draft &member) {
                    const std::string_view access = text_of(member, "access");
                    draft *own = mTree.find("members");
                    if (own == nullptr || (!access.empty() && access != "PRIVATE")) {
                        return false;
                    }
                    const auto is_member = [&member](const draft::entry &each) { return each.value.get() == &member; };
                    constexpr std::array<std::string_view, 2> LISTS = {"properties", "functions"};
                    for (const std::string_view list : LISTS) {
                        const draft *members = own->find(list);
                        if (members != nullptr &&
                            std::any_of(members->entries.begin(), members->entries.end(), is_member)) {
                            return true;
                        }
                    }
                    return false;
                }

                [[nodiscard]] static bool is_overridable(draft &function) {
                    const draft *flag = function.find("overridable");
                    return flag != nullptr && flag->raw != nullptr && yyjson_is_true(flag->raw);
                }

                // An inherited member of a list of the contract or of the root's "members", or nullptr.
                [[nodiscard]] draft *find_listed(std::string_view list, u32 id) {
                    if (mReader.is_own_id(id)) {
                        return nullptr;
                    }
                    for (const std::string_view block : {std::string_view("contract"), std::string_view("members")}) {
                        draft *object = mTree.find(block);
                        draft *members = object != nullptr ? object->find(list) : nullptr;
                        if (members == nullptr || !members->array) {
                            continue;
                        }
                        members->expand();
                        for (const draft::entry &each : members->entries) {
                            const draft *number = each.value->find("id");
                            if (number != nullptr && mReader.read_id_value(number->raw) == id) {
                                return each.value.get();
                            }
                        }
                    }
                    return nullptr;
                }

                /*---------------------------------------------------------------------------*/
                // Added nodes

                void add_node(yyjson_val *item, const std::string &pointer, u32 line) {
                    const std::vector<json_member> members =
                      mReader.members(item, pointer, INHERITANCE_ADD_MEMBERS, {}, "an added node");
                    line = members.empty() ? line : mReader.line_of(members.front().key, line);
                    const json_member *node = find_member(members, "node");
                    if (node == nullptr || !yyjson_is_obj(node->value)) {
                        fail("UI_SCHEMA", pointer + "/node", line, "\"add\" needs a \"node\", a JSON object");
                        return;
                    }
                    draft *parent = find_node(members, "parent", pointer, line);
                    if (parent == nullptr) {
                        return;
                    }
                    draft *children = parent->find("children");
                    if (children == nullptr) {
                        // The key is in no text, so what is wrong with the list is said at the parent's line.
                        auto made = std::make_unique<draft>();
                        made->origin = pointer;
                        made->line = line;
                        made->array = true;
                        made->open = true;
                        children = parent->set(inheritance_key("children"), std::move(made));
                    } else if (!children->array) {
                        return;     // the reader says that "children" is no array
                    }
                    children->expand();
                    auto place = children->entries.end();
                    if (const json_member *after = find_member(members, "after")) {
                        const std::optional<u32> sibling = mReader.read_id_value(after->value);
                        const auto is_sibling = [this, &sibling](const draft::entry &each) {
                            const draft *id = each.value->find("id");
                            return sibling && id != nullptr && mReader.read_id_value(id->raw) == sibling;
                        };
                        const auto found = std::find_if(children->entries.begin(), children->entries.end(), is_sibling);
                        if (found != children->entries.end()) {
                            place = found + 1;
                        } else {
                            const std::string message = "the parent has no such child, so the node goes last";
                            const u32 at = mReader.line_of(after->key, line);
                            warn("UI_EXTENDS_ANCHOR_MISSING", pointer + "/after", at, message);
                        }
                    }
                    const u32 nodeLine = line_in(node->value, mReader.line_of(node->key, line));
                    children->entries.insert(
                      place,
                      draft::entry{.value = draft::of(node->value, pointer + "/node", nodeLine)}
                    );
                }
        };

        /*---------------------------------------------------------------------------*/
        // The chain

        // Whether a node of the tree nests one of 'paths'.
        [[nodiscard]] const std::string *inheritance_nested(yyjson_val *node, std::span<const std::string> paths) {
            std::vector<yyjson_val *> open = {node};
            while (!open.empty()) {
                yyjson_val *next = open.back();
                open.pop_back();
                // A row template is a node, or the path of a widget as "use" is.
                const std::string_view use =
                  inheritance_text(yyjson_is_str(next) ? next : yyjson_obj_get(next, "use"));
                const auto found = std::find(paths.begin(), paths.end(), use);
                if (found != paths.end() && !use.empty()) {
                    return &*found;
                }
                if (yyjson_val *row = yyjson_obj_get(yyjson_obj_get(next, "repeat"), "template")) {
                    open.push_back(row);
                }
                yyjson_arr_iter iterator = yyjson_arr_iter_with(yyjson_obj_get(next, "children"));
                while (yyjson_val *child = yyjson_arr_iter_next(&iterator)) {
                    open.push_back(child);
                }
            }
            return nullptr;
        }

        // The nodes a document writes: its root, or those it adds and the templates it gives inherited repeats.
        [[nodiscard]] const std::string *inheritance_uses(yyjson_val *document, std::span<const std::string> paths) {
            if (const std::string *found = inheritance_nested(yyjson_obj_get(document, "root"), paths)) {
                return found;
            }
            yyjson_arr_iter iterator = yyjson_arr_iter_with(yyjson_obj_get(document, "add"));
            while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                if (const std::string *found = inheritance_nested(yyjson_obj_get(item, "node"), paths)) {
                    return found;
                }
            }
            iterator = yyjson_arr_iter_with(yyjson_obj_get(document, "overrides"));
            while (yyjson_val *item = yyjson_arr_iter_next(&iterator)) {
                if (inheritance_text(yyjson_obj_get(item, "prop")) == "repeat") {
                    yyjson_val *row = yyjson_obj_get(yyjson_obj_get(item, "value"), "template");
                    if (const std::string *found = inheritance_nested(row, paths)) {
                        return found;
                    }
                }
            }
            return nullptr;
        }

        // What a document that extends another says itself, before anything is merged: the merged tree would have its
        // base's. False after reporting what is missing.
        [[nodiscard]] bool inheritance_check_own(json_reader &reader, yyjson_val *own) {
            const usize before = reader.problem_count();
            for (const std::string_view name : {"nextNodeId", "nextMemberId", "contract"}) {
                if (inheritance_key_of(own, name) == nullptr) {
                    const std::string message = std::format("a UI document needs \"{}\"", name);
                    reader.fail("UI_SCHEMA", "/" + std::string(name), 1, message);
                }
            }
            yyjson_val *contract = yyjson_obj_get(own, "contract");
            if (yyjson_is_obj(contract) && yyjson_obj_get(contract, "name") == nullptr) {
                const u32 line = reader.line_of(inheritance_key_of(own, "contract"), 1);
                reader.fail("UI_SCHEMA", "/contract/name", line, "a contract needs a \"name\"");
            }
            inheritance_check_repeats(reader, own, {});
            return reader.problem_count() == before;
        }

        [[nodiscard]] std::string inheritance_path(std::span<const std::string> paths, std::string_view last) {
            std::string text = {};
            for (const std::string &path : paths) {
                text += (path.empty() ? std::string("this document") : path) + " -> ";
            }
            return text + std::string(last);
        }
    }

    std::optional<std::vector<program_ancestor>> flatten_chain(
      json_reader &reader,
      std::string_view file,
      const document_source &bases,
      std::vector<ui_diagnostic> &warnings
    ) {
        yyjson_val *own = reader.root();
        std::vector<json_member> header = {};
        for (const std::string_view name : {"format", "version"}) {
            if (yyjson_val *key = inheritance_key_of(own, name)) {
                header.push_back({.name = name, .key = key, .value = yyjson_obj_iter_get_val(key)});
            }
        }
        if (!check_header(reader, header)) {
            return std::nullopt;
        }
        const u32 line = reader.line_of(inheritance_key_of(own, "extends"), 1);
        const auto refuse = [&reader, line](std::string_view code, std::string message) {
            reader.fail(code, "/extends", line, std::move(message));
            return std::nullopt;
        };
        if (inheritance_text(yyjson_obj_get(own, "kind")) != "WIDGET") {
            return refuse("UI_EXTENDS_KIND", "only a WIDGET extends another document");
        }
        if (!inheritance_check_own(reader, own)) {
            return std::nullopt;
        }

        // The documents above this one, the nearest first.
        std::vector<std::string> paths = {std::string(file)};
        std::vector<yyjson_val *> levels = {own};
        std::string text = {};
        while (yyjson_val *extends = yyjson_obj_get(levels.back(), "extends")) {
            const std::string base(inheritance_text(extends));
            if (!is_asset_path(base) || !base.ends_with(DOCUMENT_EXTENSION)) {
                return refuse(
                  "UI_ASSET_PATH_INVALID",
                  std::format("\"extends\" must be the asset path of a UI document (*{})", DOCUMENT_EXTENSION)
                );
            }
            if (std::find(paths.begin(), paths.end(), base) != paths.end()) {
                return refuse("UI_EXTENDS_CYCLE", std::format("{} goes in a circle", inheritance_path(paths, base)));
            }
            if (paths.size() == MAX_EXTENDS_DEPTH) {
                const std::string message =
                  std::format("{} is longer than {} documents", inheritance_path(paths, base), MAX_EXTENDS_DEPTH);
                return refuse("UI_EXTENDS_DEPTH", message);
            }
            const std::string_view mount = inheritance_mount(base);
            if (!paths.back().empty() && mount != "engine" && mount != inheritance_mount(paths.back())) {
                const std::string message =
                  std::format("'{}' extends '{}': a base is in the same mount or in engine://", paths.back(), base);
                return refuse("UI_EXTENDS_MOUNT", message);
            }
            core::result<std::string> read = bases ? bases(base) : core::result<std::string>(std::string());
            if (!bases || !read.has_value()) {
                const std::string reason = bases ? read.get_error().message() : "no documents can be read here";
                return refuse("UI_EXTENDS_BASE_FAILED", std::format("'{}' cannot be read: {}", base, reason));
            }
            if (paths.size() == 1) {
                text = read.value();
            }
            yyjson_val *level = reader.add_source(std::move(read).value(), base);
            if (level == nullptr) {
                return refuse("UI_EXTENDS_BASE_FAILED", std::format("'{}' is not a JSON object", base));
            }
            if (inheritance_text(yyjson_obj_get(level, "kind")) != "WIDGET") {
                return refuse("UI_EXTENDS_KIND", std::format("'{}' is no WIDGET, and only a WIDGET is extended", base));
            }
            paths.push_back(base);
            levels.push_back(level);
            if (const std::string *nested = inheritance_uses(level, paths); nested != nullptr) {
                const std::string built = nested->empty() ? std::string("this document") : "'" + *nested + "'";
                return refuse("UI_EXTENDS_CYCLE", std::format("'{}' nests {}, which is built on it", base, built));
            }
        }

        // The base by itself: what is wrong there is said once, as the base's.
        std::vector<ui_diagnostic> problems = {};
        const core::result<parsed_document> base = parse_document(text, paths[1], problems, bases);
        if (!base.has_value()) {
            const ui_diagnostic &first = problems.front();
            const std::string message = std::format(
              "'{}' has {} of its own; the first is {}:{}: {} at '{}': {}",
              paths[1],
              problems.size() == 1 ? "a problem" : "problems",
              first.file,
              first.line,
              first.code,
              first.pointer,
              first.message
            );
            return refuse("UI_EXTENDS_BASE_FAILED", message);
        }
        const program_contract &contract = base.value().program.contract;
        std::vector<program_ancestor> ancestors = {program_ancestor{
          .name = contract.name,
          .hash = contract.hash,
          .publicHash = base.value().program.publicHash,
          .properties = static_cast<u16>(contract.properties.size()),
          .elementMembers = static_cast<u16>(contract.first_event() - contract.properties.size()),
          .events = static_cast<u16>(contract.events.size()),
        }};
        const std::vector<program_ancestor> &above = base.value().program.ancestors;
        ancestors.insert(ancestors.end(), above.begin(), above.end());
        yyjson_val *ownContract = yyjson_obj_get(own, "contract");
        const std::string_view name = inheritance_text(yyjson_obj_get(ownContract, "name"));
        for (const program_ancestor &ancestor : ancestors) {
            if (ancestor.name == name) {
                const std::string message = std::format("'{}' is the name of a contract this one extends", name);
                const u32 nameLine = reader.line_of(inheritance_key_of(ownContract, "name"), line);
                reader.fail("UI_EXTENDS_CONTRACT_NAME", "/contract/name", nameLine, message);
                return std::nullopt;
            }
        }

        const usize before = reader.problem_count();
        const std::unique_ptr<draft> tree = draft::of(levels.back(), "");
        for (usize level = levels.size() - 1; level-- > 0;) {
            level_merger(reader, *tree, levels[level], level == 0, warnings).merge();
        }
        if (reader.problem_count() != before) {
            return std::nullopt;
        }
        reader.set_merged(draft_writer(reader).write(*tree));
        return ancestors;
    }
}
