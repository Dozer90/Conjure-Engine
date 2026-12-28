#include "json_reader.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <system_error>
#include <utility>

namespace conjure::ui::detail {

    json_reader::json_reader(std::string_view text, std::string_view file, std::vector<ui_diagnostic> &diagnostics) :
        mDiagnostics(diagnostics) {
        const yyjson_read_err readError = read_source(text, std::string(file));
        if (mSources.back().document == nullptr) {
            const char *reason = readError.msg != nullptr ? readError.msg : "unknown error";
            const u32 line = line_at(mSources.back(), readError.pos);
            fail("UI_JSON_INVALID", "", line, std::format("the file is not valid JSON: {}", reason));
        }
    }

    json_reader::~json_reader() = default;

    yyjson_read_err json_reader::read_source(std::string_view text, std::string file) {
        source read = {};
        read.buffer.assign(text.size() + YYJSON_PADDING_SIZE, '\0');
        std::copy(text.begin(), text.end(), read.buffer.begin());
        for (usize at = text.find('\n'); at != std::string_view::npos; at = text.find('\n', at + 1)) {
            read.newlines.push_back(at);
        }
        read.size = text.size();
        read.file = std::move(file);
        if (!mSources.empty()) {
            const source &before = mSources.back();
            read.firstLine = before.firstLine + static_cast<u32>(before.newlines.size()) + 1u;
        }
        yyjson_read_err readError = {};
        read.document.reset(
          yyjson_read_opts(read.buffer.data(), text.size(), YYJSON_READ_INSITU, nullptr, &readError)
        );
        mSources.push_back(std::move(read));        // moving a buffer keeps its bytes where they are
        return readError;
    }

    yyjson_val *json_reader::add_source(std::string text, std::string file) {
        static_cast<void>(read_source(text, std::move(file)));
        yyjson_val *root = yyjson_doc_get_root(mSources.back().document.get());
        return yyjson_is_obj(root) ? root : nullptr;
    }

    void json_reader::set_merged(merged_document merged) {
        mMerged = std::move(merged);
    }

    yyjson_val *json_reader::root() const noexcept {
        if (!mMerged.values.empty()) {
            // yyjson reads through pointers to mutable values, and nothing here writes one.
            return const_cast<yyjson_val *>(mMerged.values.data());
        }
        return yyjson_doc_get_root(mSources.front().document.get());
    }

    usize json_reader::source_of(const yyjson_val *value) const noexcept {
        const std::less<const yyjson_val *> before = {};
        const std::vector<yyjson_val> &values = mMerged.values;
        if (!values.empty() && !before(value, values.data()) && before(value, values.data() + values.size())) {
            const usize place = static_cast<usize>(value - values.data());
            const auto next = std::upper_bound(
              mMerged.segments.begin(),
              mMerged.segments.end(),
              place,
              [](usize wanted, const merged_document::segment &each) { return wanted < each.first; }
            );
            return next != mMerged.segments.begin() ? (next - 1)->source : 0;
        }
        for (usize index = 0; index < mSources.size(); ++index) {
            yyjson_doc *document = mSources[index].document.get();
            const yyjson_val *first = yyjson_doc_get_root(document);
            const usize count = yyjson_doc_get_val_count(document);
            if (first != nullptr && !before(value, first) && before(value, first + count)) {
                return index;
            }
        }
        return 0;
    }

    u32 json_reader::level_of(std::string_view text) const noexcept {
        const std::less<const char *> before = {};
        const u32 own = static_cast<u32>(mSources.size() - 1);
        for (u32 index = 0; index < mSources.size(); ++index) {
            const std::vector<char> &buffer = mSources[index].buffer;
            if (!before(text.data(), buffer.data()) && before(text.data(), buffer.data() + buffer.size())) {
                return own - index;
            }
        }
        return own;
    }

    std::string_view json_reader::file_at(u32 level) const noexcept {
        return level < mSources.size() ? std::string_view(mSources[mSources.size() - 1 - level].file)
                                       : std::string_view();
    }

    std::optional<u32> json_reader::read_id_value(const yyjson_val *value) const noexcept {
        yyjson_val *read = const_cast<yyjson_val *>(value);
        const usize depth = mSources.size() - 1 - std::min(source_of(value), mSources.size() - 1);
        if (yyjson_is_uint(read)) {
            const u64 id = yyjson_get_uint(read);
            if (id >= DOCUMENT_ID_LIMIT) {
                return std::nullopt;
            }
            return static_cast<u32>(depth) * DOCUMENT_ID_LIMIT + static_cast<u32>(id);
        }
        if (!yyjson_is_str(read)) {
            return std::nullopt;
        }
        const std::string_view text(yyjson_get_str(read), yyjson_get_len(read));
        const usize up = std::min(text.find_first_not_of('^'), text.size());
        u32 id = 0;
        const char *end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data() + up, end, id);
        if (up == 0 || up > depth || parsed.ec != std::errc() || parsed.ptr != end || id >= DOCUMENT_ID_LIMIT) {
            return std::nullopt;
        }
        return static_cast<u32>(depth - up) * DOCUMENT_ID_LIMIT + id;
    }

    const json_reader::source &json_reader::source_at(u32 line) const noexcept {
        const auto later = std::find_if(mSources.begin(), mSources.end(), [line](const source &each) {
            return each.firstLine >= line;
        });
        return later != mSources.begin() ? *(later - 1) : mSources.front();
    }

    void json_reader::settle(std::vector<ui_diagnostic> &diagnostics, bool merged) const {
        if (mSources.size() < 2) {
            return;
        }
        for (ui_diagnostic &diagnostic : diagnostics) {
            // The graft nearest to the value says where it stands in its own document.
            const merged_document::graft *nearest = nullptr;
            for (const merged_document::graft &graft : mMerged.grafts) {
                const bool holds = diagnostic.pointer.starts_with(graft.merged) &&
                  (diagnostic.pointer.size() == graft.merged.size() || diagnostic.pointer[graft.merged.size()] == '/');
                if (merged && holds && (nearest == nullptr || graft.merged.size() > nearest->merged.size())) {
                    nearest = &graft;
                }
            }
            if (nearest != nullptr) {
                diagnostic.pointer = nearest->origin + diagnostic.pointer.substr(nearest->merged.size());
                const bool elsewhere = &source_at(diagnostic.line) != &source_at(nearest->line);
                if (nearest->line != 0 && (elsewhere || diagnostic.line < nearest->line)) {
                    diagnostic.line = nearest->line;
                }
            }
            const source &from = source_at(diagnostic.line);
            diagnostic.line -= from.firstLine;
            diagnostic.file = from.file;
        }
    }

    std::optional<f32> json_reader::read_number(const json_member &member, const std::string &pointer) {
        const f64 value = yyjson_get_num(member.value);
        if (!yyjson_is_num(member.value) || !std::isfinite(value) ||
            std::fabs(value) > static_cast<f64>(std::numeric_limits<f32>::max())) {
            fail(
              "UI_SCHEMA",
              pointer,
              line_of(member.key, 1),
              std::format("'{}' must be a number", member.name)
            );
            return std::nullopt;
        }
        return static_cast<f32>(value);
    }

    std::optional<bool> json_reader::read_bool(const json_member &member, const std::string &pointer) {
        if (!yyjson_is_bool(member.value)) {
            fail(
              "UI_SCHEMA",
              pointer,
              line_of(member.key, 1),
              std::format("'{}' must be true or false", member.name)
            );
            return std::nullopt;
        }
        return yyjson_get_bool(member.value);
    }

    std::optional<u8> json_reader::read_choice(
      const json_member &member,
      const std::string &pointer,
      std::span<const std::string_view> choices
    ) {
        const std::optional<std::string_view> text = read_string(member, pointer);
        if (!text) {
            return std::nullopt;
        }
        const auto found = std::find(choices.begin(), choices.end(), *text);
        if (found != choices.end()) {
            return static_cast<u8>(found - choices.begin());
        }
        std::string list = {};
        for (usize index = 0; index < choices.size(); ++index) {
            list += index == 0 ? "" : index + 1 == choices.size() ? " or " : ", ";
            list += choices[index];
        }
        fail(
          "UI_SCHEMA",
          pointer,
          line_of(member.key, 1),
          std::format("\"{}\" must be {}, not '{}'", member.name, list, *text)
        );
        return std::nullopt;
    }

    u32 json_reader::line_at(const source &text, usize position) noexcept {
        const auto before = std::lower_bound(text.newlines.begin(), text.newlines.end(), position);
        return text.firstLine + 1u + static_cast<u32>(before - text.newlines.begin());
    }

    u32 json_reader::line_of(yyjson_val *value, u32 fallback) const noexcept {
        if (value == nullptr || !yyjson_is_str(value)) {
            return fallback;
        }
        const char *text = yyjson_get_str(value);
        const std::less<const char *> before = {};
        for (const source &each : mSources) {
            const char *base = each.buffer.data();
            if (!before(text, base) && !before(base + each.size, text)) {
                return line_at(each, static_cast<usize>(text - base));
            }
        }
        return fallback;
    }

    void json_reader::fail(std::string_view code, std::string pointer, u32 line, std::string message) {
        mDiagnostics.push_back(ui_diagnostic{
          .code = std::string(code),
          .file = mSources.front().file,
          .pointer = std::move(pointer),
          .line = line,
          .message = std::move(message),
        });
    }

    std::vector<json_member> json_reader::members(
      yyjson_val *object,
      std::string_view pointer,
      std::span<const std::string_view> known,
      std::span<const std::string_view> later,
      std::string_view where,
      bool namesAreData
    ) {
        std::vector<json_member> found = {};
        yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
        yyjson_val *key = nullptr;
        while ((key = yyjson_obj_iter_next(&iterator)) != nullptr) {
            const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
            std::string memberPointer = std::format("{}/{}", pointer, pointer_token(name));
            const u32 line = line_of(key, 1);
            if (std::find(later.begin(), later.end(), name) != later.end()) {
                fail(
                  "UI_NOT_YET_SUPPORTED",
                  std::move(memberPointer),
                  line,
                  std::format("'{}' is not supported in this version of the engine", name)
                );
                continue;
            }
            if (std::find(known.begin(), known.end(), name) == known.end()) {
                fail(
                  "UI_SCHEMA",
                  std::move(memberPointer),
                  line,
                  std::format("'{}' is not a member of {}", name, where)
                );
                continue;
            }
            if (find_member(found, name) != nullptr) {
                fail("UI_SCHEMA", std::move(memberPointer), line, std::format("'{}' appears twice", name));
                continue;
            }
            yyjson_val *value = yyjson_obj_iter_get_val(key);
            if (!namesAreData && name == "notes" && !yyjson_is_str(value)) {
                fail("UI_SCHEMA", std::move(memberPointer), line, "'notes' must be a string");
                continue;
            }
            found.push_back(json_member{.name = name, .key = key, .value = value});
        }
        return found;
    }

    std::optional<std::string_view> json_reader::read_string(const json_member &member, const std::string &pointer) {
        if (!yyjson_is_str(member.value)) {
            fail("UI_SCHEMA", pointer, line_of(member.key, 1), std::format("'{}' must be a string", member.name));
            return std::nullopt;
        }
        return std::string_view(yyjson_get_str(member.value), yyjson_get_len(member.value));
    }

    const json_member *find_member(std::span<const json_member> members, std::string_view name) noexcept {
        const auto found = std::find_if(members.begin(), members.end(), [name](const json_member &member) {
            return member.name == name;
        });
        return found == members.end() ? nullptr : &*found;
    }

    std::string pointer_token(std::string_view name) {
        std::string token = {};
        token.reserve(name.size());
        for (const char character : name) {
            if (character == '~') {
                token += "~0";
            } else if (character == '/') {
                token += "~1";
            } else {
                token += character;
            }
        }
        return token;
    }

    bool is_asset_path(std::string_view path) noexcept {
        const usize separator = path.find("://");
        if (separator == std::string_view::npos || separator == 0) {
            return false;
        }
        const std::string_view mount = path.substr(0, separator);
        if (!(mount[0] >= 'a' && mount[0] <= 'z')) {
            return false;
        }
        for (const char character : mount) {
            const bool lower = character >= 'a' && character <= 'z';
            const bool digit = character >= '0' && character <= '9';
            if (!lower && !digit && character != '_') {
                return false;
            }
        }
        std::string_view rest = path.substr(separator + 3);
        if (rest.empty()) {
            return false;
        }
        for (const char character : rest) {
            if (character == '\\' || static_cast<unsigned char>(character) < 0x20u) {
                return false;
            }
        }
        while (true) {
            const usize slash = rest.find('/');
            const std::string_view segment = rest.substr(0, slash);
            if (segment.empty() || segment == "." || segment == "..") {
                return false;
            }
            if (slash == std::string_view::npos) {
                return true;
            }
            rest = rest.substr(slash + 1);
        }
    }

    core::error document_error(std::vector<ui_diagnostic> &diagnostics) {
        const auto byLine = [](const ui_diagnostic &left, const ui_diagnostic &right) {
            return left.line < right.line;
        };
        std::stable_sort(diagnostics.begin(), diagnostics.end(), byLine);
        std::string text = {};
        for (const ui_diagnostic &diagnostic : diagnostics) {
            if (!text.empty()) {
                text += '\n';
            }
            text += std::format(
              "{}:{}: {} at '{}': {}",
              diagnostic.file,
              diagnostic.line,
              diagnostic.code,
              diagnostic.pointer,
              diagnostic.message
            );
        }
        return core::make_error(ui_error::DOCUMENT_INVALID, "{}", text);
    }
}

// The registration name rule (ui_registry.h). It lives in the model because the UI document reader uses it as well as
// the registry.
namespace conjure::ui {

    namespace {

        // The reserved keywords of C#, sorted: a registration becomes the C# property UI.Instances.<Name>, and a
        // member a C# property, which one of these would stop compiling.
        constexpr std::array<std::string_view, 77> JSON_READER_CSHARP_KEYWORDS = {
          "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const",
          "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit", "extern",
          "false", "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int", "interface",
          "internal", "is", "lock", "long", "namespace", "new", "null", "object", "operator", "out", "override",
          "params", "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed", "short",
          "sizeof", "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true", "try", "typeof",
          "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual", "void", "volatile", "while"
        };

        [[nodiscard]] bool json_reader_is_ascii_letter(char character) noexcept {
            return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        }
    }

    bool is_registration_name(std::string_view name) noexcept {
        if (name.empty() || name.size() > detail::REGISTRATION_NAME_MAX_BYTES) {
            return false;
        }
        if (!json_reader_is_ascii_letter(name[0]) && name[0] != '_') {
            return false;
        }
        const bool identifier = std::all_of(name.begin(), name.end(), [](char character) {
            return json_reader_is_ascii_letter(character) || (character >= '0' && character <= '9') || character == '_';
        });
        return identifier &&
          !std::binary_search(JSON_READER_CSHARP_KEYWORDS.begin(), JSON_READER_CSHARP_KEYWORDS.end(), name);
    }
}
