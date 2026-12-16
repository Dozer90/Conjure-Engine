#include "json_reader.h"

#include "conjure/ui/handles.h"

#include "conjure/core/error.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace conjure::ui::detail {

    json_reader::json_reader(std::string_view text, std::string_view file, std::vector<ui_diagnostic> &diagnostics) :
        mBuffer(text.size() + YYJSON_PADDING_SIZE, '\0'),
        mText(text),
        mFile(file),
        mDiagnostics(diagnostics) {
        std::copy(text.begin(), text.end(), mBuffer.begin());
        yyjson_read_err readError = {};
        mDocument.reset(yyjson_read_opts(mBuffer.data(), text.size(), YYJSON_READ_INSITU, nullptr, &readError));
        if (mDocument == nullptr) {
            const char *reason = readError.msg != nullptr ? readError.msg : "unknown error";
            fail("UI_JSON_INVALID", "", line_at(readError.pos), std::format("the file is not valid JSON: {}", reason));
        }
    }

    json_reader::~json_reader() = default;

    yyjson_val *json_reader::root() const noexcept {
        return mDocument == nullptr ? nullptr : yyjson_doc_get_root(mDocument.get());
    }

    u32 json_reader::line_at(usize position) const noexcept {
        const std::string_view before = mText.substr(0, std::min(position, mText.size()));
        return 1u + static_cast<u32>(std::count(before.begin(), before.end(), '\n'));
    }

    u32 json_reader::line_of(yyjson_val *value, u32 fallback) const noexcept {
        if (value == nullptr || !yyjson_is_str(value)) {
            return fallback;
        }
        const char *text = yyjson_get_str(value);
        const char *base = mBuffer.data();
        if (text < base || text > base + mText.size()) {
            return fallback;
        }
        return line_at(static_cast<usize>(text - base));
    }

    void json_reader::fail(std::string_view code, std::string pointer, u32 line, std::string message) {
        mDiagnostics.push_back(ui_diagnostic{
          .code = std::string(code),
          .file = mFile,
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
      std::string_view where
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
            if (name == "notes" && !yyjson_is_str(value)) {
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
