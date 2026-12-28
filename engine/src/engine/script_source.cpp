#include "conjure/engine/script_source.h"

#include "engine/script_asset_source.h"

#include "conjure/engine/project_scripts.h"

#include "conjure/core/hash.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <utility>

namespace conjure::engine {

    script_section_state script_section_status(const script_section_facts &facts) noexcept {
        if (!facts.isDeclared && facts.mayBeMissing && !facts.isCompiling && !facts.hasFileError &&
            !facts.hasBuildError) {
            return script_section_state::MISSING;
        }
        if (!facts.hasRuntime) {
            return script_section_state::NO_RUNTIME;
        }
        if (facts.isCompiling) {
            return script_section_state::COMPILING;
        }
        if (facts.hasFileError) {
            return script_section_state::FILE_ERROR;
        }
        if (facts.hasBuildError && !facts.isLoaded) {
            return script_section_state::BUILD_ERROR;
        }
        if (facts.isLeftOut) {
            return script_section_state::LEFT_OUT;
        }
        if (facts.isDeclared && facts.isCompiled && !facts.isUsable) {
            return script_section_state::UNUSABLE;
        }
        if (!facts.isLoaded) {
            return script_section_state::NOT_COMPILED;
        }
        if (facts.isChanged) {
            return script_section_state::CHANGED;
        }
        return facts.isNotRunning ? script_section_state::NOT_RUNNING : script_section_state::LOADED;
    }
}

namespace conjure::engine::csharp {

    namespace {
        /*-------------------------------------------------------------------*/
        // Words and symbols

        enum class token_kind : u8 {
            END,
            WORD,               // an identifier or a keyword
            VERBATIM_WORD,      // an identifier written with '@', never a keyword
            SYMBOL,
            LITERAL,
            BRANCH_START,       // #if
            BRANCH_NEXT,        // #elif
            BRANCH_ELSE,        // #else
            BRANCH_END,         // #endif
        };

        struct token {
            token_kind kind = token_kind::END;
            std::string_view text = "";
            usize line = 0;

            [[nodiscard]] bool is_word(std::string_view word) const noexcept {
                return kind == token_kind::WORD && text == word;
            }

            [[nodiscard]] bool is_symbol(char symbol) const noexcept {
                return kind == token_kind::SYMBOL && text.front() == symbol;
            }

            [[nodiscard]] bool is_name() const noexcept {
                return kind == token_kind::WORD || kind == token_kind::VERBATIM_WORD;
            }
        };

        /// <summary>
        /// How many bytes at the start of 'text' are white space outside ASCII, as the C# compiler sees it: the
        /// no-break space, Unicode's other space separators, and the byte order mark. 0 for anything else.
        /// </summary>
        [[nodiscard]] usize wide_space_length(std::string_view text) noexcept {
            if (text.empty() || static_cast<u8>(text.front()) < 0x80) {
                return 0;
            }
            constexpr std::string_view SPACES[] = {
                "\xC2\xA0", "\xE1\x9A\x80", "\xE2\x80\xAF", "\xE2\x81\x9F", "\xE3\x80\x80", "\xEF\xBB\xBF",
            };
            for (const std::string_view space : SPACES) {
                if (text.starts_with(space)) {
                    return space.size();
                }
            }
            // U+2000 to U+200A.
            const bool isFixedWidth = text.size() >= 3 && text.starts_with("\xE2\x80") &&
              static_cast<u8>(text[2]) >= 0x80 && static_cast<u8>(text[2]) <= 0x8A;
            return isFixedWidth ? 3 : 0;
        }

        [[nodiscard]] bool is_word_start(char character) noexcept {
            // Every byte of a letter outside ASCII is 0x80 or higher.
            return core::str::is_alpha(character) || character == '_' || static_cast<u8>(character) >= 0x80;
        }

        [[nodiscard]] bool is_word_part(char character) noexcept {
            return is_word_start(character) || core::str::is_digit(character);
        }

        /// <summary>
        /// Splits C# into words and symbols. Comments are skipped, and so is what a string holds, code between the
        /// braces of an interpolated one included.
        /// </summary>
        class tokenizer {
            private:
                // An interpolated string can hold code with another one. A source that nests deeper is not a real one.
                static constexpr usize MAX_STRING_DEPTH = 64;

                std::string_view mText = "";
                usize mAt = 0;
                usize mLine = 1;
                usize mStringDepth = 0;
                bool mOnlySpaceBefore = true;    // on this line
                bool mIsComplete = true;

                [[nodiscard]] char peek(usize ahead = 0) const noexcept {
                    return mAt + ahead < mText.size() ? mText[mAt + ahead] : '\0';
                }

                [[nodiscard]] bool done() const noexcept {
                    return mAt >= mText.size();
                }

                void advance(usize count = 1) noexcept {
                    for (; count > 0 && !done(); --count) {
                        if (mText[mAt] == '\n') {
                            ++mLine;
                            mOnlySpaceBefore = true;
                        }
                        ++mAt;
                    }
                }

                [[nodiscard]] usize run_of(char character) const noexcept {
                    usize length = 0;
                    while (mAt + length < mText.size() && mText[mAt + length] == character) {
                        ++length;
                    }
                    return length;
                }

                void skip_line() noexcept {
                    while (!done() && peek() != '\n') {
                        ++mAt;
                    }
                }

                void skip_block_comment() noexcept {
                    advance(2);
                    while (!done() && !(peek() == '*' && peek(1) == '/')) {
                        advance();
                    }
                    if (done()) {
                        mIsComplete = false;
                        return;
                    }
                    advance(2);
                }

                void skip_character_literal() noexcept {
                    advance();
                    while (!done() && peek() != '\n') {
                        const char character = peek();
                        advance(character == '\\' && peek(1) != '\n' ? 2 : 1);
                        if (character == '\'') {
                            return;
                        }
                    }
                    mIsComplete = false;
                }

                /// <summary>
                /// The format behind the ':' of "{value:0.00}", where a quote opens nothing. False when the string
                /// or the line ends before its brace.
                /// </summary>
                [[nodiscard]] bool skip_format() noexcept {
                    while (!done() && peek() != '}' && peek() != '\n') {
                        const bool isPair = peek() == '\\' || (peek() == '"' && peek(1) == '"');
                        if (peek() == '"' && !isPair) {
                            return false;
                        }
                        advance(isPair ? 2 : 1);
                    }
                    return peek() == '}';
                }

                /// <summary>
                /// The code between the braces of an interpolated string, its closing braces included.
                /// </summary>
                void skip_hole(usize braces) {
                    usize depth = 0;
                    while (!done()) {
                        const token next = read();
                        if (next.is_symbol('(') || next.is_symbol('[') || next.is_symbol('{')) {
                            ++depth;
                        } else if (depth > 0) {
                            const bool closes = next.is_symbol(')') || next.is_symbol(']') || next.is_symbol('}');
                            depth -= closes ? 1U : 0U;
                        } else if (next.is_symbol('}')) {
                            advance(std::min(run_of('}'), braces - 1));
                            return;
                        } else if (next.is_symbol(':') && peek() == ':') {
                            advance();
                        } else if (next.is_symbol(':')) {
                            if (!skip_format()) {
                                mIsComplete = false;
                                return;
                            }
                        } else if (next.is_symbol(';')) {
                            mIsComplete = false;
                            return;    // no expression holds one: the closing brace is missing
                        }
                    }
                    mIsComplete = false;
                }

                void enter_hole(usize braces) {
                    if (mStringDepth >= MAX_STRING_DEPTH) {
                        mIsComplete = false;
                        return;
                    }
                    ++mStringDepth;
                    skip_hole(braces);
                    --mStringDepth;
                }

                /// <summary>
                /// The rest of "..." or @"..." behind its opening quote. One that is not closed ends with its line.
                /// </summary>
                void skip_quoted(bool isVerbatim, bool isInterpolated) {
                    while (!done()) {
                        const char character = peek();
                        if (character == '\n' && !isVerbatim) {
                            mIsComplete = false;
                            return;
                        }
                        if (character == '"' && !(isVerbatim && peek(1) == '"')) {
                            advance();
                            return;
                        }
                        if (character == '"' || (character == '\\' && !isVerbatim && peek(1) != '\n')) {
                            advance(2);
                            continue;
                        }
                        if (character == '{' && isInterpolated) {
                            const bool isEscaped = peek(1) == '{';
                            advance(isEscaped ? 2 : 1);
                            if (!isEscaped) {
                                enter_hole(1);
                            }
                            continue;
                        }
                        advance();
                    }
                    mIsComplete = false;
                }

                /// <summary>
                /// The rest of a raw string behind its opening quotes: it ends at as many quotes, and a hole opens
                /// with as many braces as it has dollar signs.
                /// </summary>
                void skip_raw(usize quotes, usize dollars) {
                    usize ahead = 0;
                    while (peek(ahead) != '\n' && mAt + ahead < mText.size()) {
                        const usize wide = wide_space_length(mText.substr(mAt + ahead));
                        if (wide == 0 && !core::str::is_space(peek(ahead))) {
                            break;
                        }
                        ahead += wide > 0 ? wide : 1;
                    }
                    const bool hasLines = peek(ahead) == '\n';
                    while (!done()) {
                        const char character = peek();
                        if (character == '\n' && !hasLines) {
                            mIsComplete = false;
                            return;
                        }
                        if (character == '"') {
                            const usize length = run_of('"');
                            advance(length);
                            if (length >= quotes) {
                                return;
                            }
                            continue;
                        }
                        if (character == '{' && dollars > 0) {
                            const usize length = run_of('{');
                            advance(length);
                            if (length >= dollars) {
                                enter_hole(dollars);
                            }
                            continue;
                        }
                        advance();
                    }
                    mIsComplete = false;
                }

                [[nodiscard]] bool skip_string() {
                    usize prefix = 0;
                    usize dollars = 0;
                    bool isVerbatim = false;
                    while (peek(prefix) == '$' || peek(prefix) == '@') {
                        dollars += peek(prefix) == '$' ? 1U : 0U;
                        isVerbatim = isVerbatim || peek(prefix) == '@';
                        ++prefix;
                    }
                    if (peek(prefix) != '"') {
                        return false;
                    }
                    advance(prefix);
                    const usize quotes = run_of('"');
                    if (!isVerbatim && quotes >= 3) {
                        advance(quotes);
                        skip_raw(quotes, dollars);
                        return true;
                    }
                    advance();
                    skip_quoted(isVerbatim, dollars > 0);
                    return true;
                }

                [[nodiscard]] std::string_view read_word() noexcept {
                    const usize begin = mAt;
                    while (!done() && is_word_part(peek()) && wide_space_length(mText.substr(mAt)) == 0) {
                        ++mAt;
                    }
                    return mText.substr(begin, mAt - begin);
                }

                /// <summary>
                /// The line of a '#'. Text behind #region or #error is prose, so nothing in it is read.
                /// </summary>
                [[nodiscard]] token_kind read_directive() noexcept {
                    advance();
                    while (!done()) {
                        const usize wide = wide_space_length(mText.substr(mAt));
                        if (wide == 0 && peek() != ' ' && peek() != '\t') {
                            break;
                        }
                        advance(wide > 0 ? wide : 1);
                    }
                    const std::string_view word = read_word();
                    skip_line();
                    if (word == "if") {
                        return token_kind::BRANCH_START;
                    }
                    if (word == "elif") {
                        return token_kind::BRANCH_NEXT;
                    }
                    if (word == "else") {
                        return token_kind::BRANCH_ELSE;
                    }
                    return word == "endif" ? token_kind::BRANCH_END : token_kind::END;
                }

            public:
                explicit tokenizer(std::string_view text) noexcept : mText(text) {}

                [[nodiscard]] bool is_complete() const noexcept {
                    return mIsComplete;
                }

                [[nodiscard]] token read() {
                    while (!done()) {
                        const char character = peek();
                        const usize wide = wide_space_length(mText.substr(mAt));
                        if (wide != 0 || core::str::is_space(character)) {
                            advance(wide > 0 ? wide : 1);
                            continue;
                        }
                        const usize line = mLine;
                        if (character == '#' && mOnlySpaceBefore) {
                            const token_kind kind = read_directive();
                            if (kind != token_kind::END) {
                                return {kind, "", line};
                            }
                            continue;
                        }
                        mOnlySpaceBefore = false;
                        if (character == '/' && peek(1) == '/') {
                            skip_line();
                            continue;
                        }
                        if (character == '/' && peek(1) == '*') {
                            skip_block_comment();
                            continue;
                        }
                        const usize start = mAt;
                        if (skip_string()) {
                            return {token_kind::LITERAL, mText.substr(start, mAt - start), line};
                        }
                        if (character == '\'') {
                            skip_character_literal();
                            return {token_kind::LITERAL, "", line};
                        }
                        if (core::str::is_digit(character)) {
                            return {token_kind::LITERAL, read_word(), line};
                        }
                        if (character == '@' && is_word_start(peek(1))) {
                            advance();
                            return {token_kind::VERBATIM_WORD, read_word(), line};
                        }
                        if (is_word_start(character)) {
                            return {token_kind::WORD, read_word(), line};
                        }
                        // An escaped letter can name a class that the compiler sees but this reader cannot spell.
                        if (character == '\\' && (peek(1) == 'u' || peek(1) == 'U')) {
                            mIsComplete = false;
                        }
                        advance();
                        return {token_kind::SYMBOL, mText.substr(mAt - 1, 1), line};
                    }
                    return {token_kind::END, "", mLine};
                }
        };

        /*-------------------------------------------------------------------*/
        // Declarations

        enum class scope_kind : u8 {
            BLOCK,
            NAMESPACE,
            TYPE,
        };

        struct scope {
            scope_kind kind = scope_kind::BLOCK;
            std::string name = "";
            bool isGeneric = false;
        };

        /// <summary>
        /// A dotted name as it is read, word by word: "Conjure.ScriptBehaviour", "Shared.Pool`1".
        /// </summary>
        struct name_reader {
            std::string text = "";
            bool expectsWord = true;

            void read(const token &next) {
                if (next.is_name() && expectsWord) {
                    text += next.text;
                    expectsWord = false;
                } else if (next.is_symbol('.') && !text.empty()) {
                    text.push_back('.');
                    expectsWord = true;
                }
            }
        };

        enum class header_part : u8 {
            NAME,
            PARAMETERS,     // from the name to the ':'
            BASES,
            CONSTRAINTS,    // from the first "where" on
        };

        /// <summary>
        /// A type declaration as far as it is read, up to its '{' or ';'.
        /// </summary>
        struct type_header {
            class_declaration declaration = {};     // fullName holds the bare name until the header ends
            header_part part = header_part::NAME;
            name_reader base = {};
            usize parentheses = 0;
            usize angles = 0;
            usize arguments = 0;    // in the outermost <>
            usize parameters = 0;   // the type's own
            bool isClass = false;
        };

        enum class reading : u8 {
            BODY,
            NAMESPACE,
            USING,
            TYPE,
        };

        /// <summary>
        /// Where in the source the reader stands. An #if copies it, so that each branch starts from the same place.
        /// </summary>
        struct read_state {
            reading mode = reading::BODY;
            std::vector<scope> scopes = {};
            std::string fileNamespace = "";     // of "namespace Game;"
            type_header type = {};
            name_reader name = {};              // of a namespace or a using
            using_directive directive = {};
            usize usingAngles = 0;
            token previous = {};
            bool sawAbstract = false;
            bool sawPartial = false;
            bool sawFile = false;
        };

        struct branch {
            read_state before = {};
            std::optional<read_state> after = std::nullopt;     // of the first branch, where reading goes on
            bool hasElse = false;
        };

        class source_reader {
            private:
                source_file mFile = {};
                read_state mState = {};
                std::vector<branch> mBranches = {};

                void forget_modifiers() noexcept {
                    mState.sawAbstract = false;
                    mState.sawPartial = false;
                    mState.sawFile = false;
                }

                void record(const read_state &state) {
                    const type_header &type = state.type;
                    if (!type.isClass || type.declaration.fullName.empty()) {
                        return;
                    }
                    class_declaration found = type.declaration;
                    found.fullName = full_name(state, own_name(type));
                    found.isGeneric = type.parameters > 0 ||
                      std::any_of(state.scopes.begin(), state.scopes.end(), [](const scope &outer) {
                          return outer.isGeneric;
                      });
                    if (!type.base.text.empty()) {
                        found.baseNames.push_back(type.base.text);
                    }
                    // One header with an #if inside ends once for each branch: together they have every base.
                    const auto same = std::find_if(
                      mFile.classes.begin(),
                      mFile.classes.end(),
                      [&found](const class_declaration &other) {
                          return other.line == found.line && other.fullName == found.fullName;
                      }
                    );
                    if (same == mFile.classes.end()) {
                        mFile.classes.push_back(std::move(found));
                        return;
                    }
                    same->baseNames.insert(same->baseNames.end(), found.baseNames.begin(), found.baseNames.end());
                }

                [[nodiscard]] static std::string own_name(const type_header &type) {
                    return type.parameters == 0
                      ? type.declaration.fullName
                      : std::format("{}`{}", type.declaration.fullName, type.parameters);
                }

                [[nodiscard]] static std::string full_name(const read_state &state, std::string_view name) {
                    std::string out = state.fileNamespace;
                    char separator = '.';
                    const auto append = [&out, &separator](std::string_view part) {
                        if (!out.empty()) {
                            out.push_back(separator);
                        }
                        out += part;
                    };
                    for (const scope &outer : state.scopes) {
                        if (outer.kind == scope_kind::BLOCK) {
                            continue;
                        }
                        append(outer.name);
                        separator = outer.kind == scope_kind::TYPE ? '+' : '.';
                    }
                    append(name);
                    return out;
                }

                void begin_type(bool isClass) {
                    mState.mode = reading::TYPE;
                    mState.type = {};
                    mState.type.isClass = isClass;
                    mState.type.declaration.isAbstract = mState.sawAbstract;
                    mState.type.declaration.isPartial = mState.sawPartial;
                    mState.type.declaration.isFileLocal = mState.sawFile;
                    forget_modifiers();
                }

                void end_type(bool hasBody) {
                    record(mState);
                    if (hasBody) {
                        mState.scopes.push_back({
                          scope_kind::TYPE,
                          own_name(mState.type),
                          mState.type.parameters > 0
                        });
                    }
                    mState.mode = reading::BODY;
                }

                [[nodiscard]] static bool is_type_keyword(const token &next) noexcept {
                    return next.is_word("class") || next.is_word("struct") || next.is_word("interface");
                }

                /// <summary>
                /// True when 'next' starts a type rather than a constraint ("where T : class").
                /// </summary>
                [[nodiscard]] bool starts_type(const token &next) const noexcept {
                    return is_type_keyword(next) && !mState.previous.is_symbol(':') &&
                      !mState.previous.is_symbol(',');
                }

                /// <summary>
                /// True when 'next' starts another type, so that the header being read was never finished.
                /// </summary>
                [[nodiscard]] bool ends_header(const token &next) const noexcept {
                    if (mState.type.part == header_part::BASES) {
                        return is_type_keyword(next);
                    }
                    const bool isAllowed =      // "where T : allows ref struct"
                      mState.type.part == header_part::CONSTRAINTS && mState.previous.is_word("ref");
                    return starts_type(next) && !isAllowed;
                }

                [[nodiscard]] bool is_in_block() const noexcept {
                    return !mState.scopes.empty() && mState.scopes.back().kind == scope_kind::BLOCK;
                }

                void read_type_arguments(const token &next, usize &angles, name_reader &name) {
                    type_header &type = mState.type;
                    if (next.is_symbol('<')) {
                        ++angles;
                        type.arguments = angles == 1 ? 1 : type.arguments;
                    } else if (next.is_symbol(',') && angles == 1) {
                        ++type.arguments;
                    } else if (next.is_symbol('>') && angles > 0) {
                        --angles;
                        if (angles == 0) {
                            name.text += std::format("`{}", type.arguments);
                        }
                    }
                }

                void read_type(const token &next) {
                    type_header &type = mState.type;
                    if (type.part == header_part::NAME) {
                        if (!next.is_name()) {
                            mState.mode = reading::BODY;
                            read_body(next);
                            return;
                        }
                        type.declaration.fullName = std::string(next.text);
                        type.declaration.line = next.line;
                        type.part = header_part::PARAMETERS;
                        return;
                    }
                    if (next.is_symbol('(') || next.is_symbol('[')) {
                        ++type.parentheses;
                        return;
                    }
                    if (type.parentheses > 0) {
                        type.parentheses -= next.is_symbol(')') || next.is_symbol(']') ? 1U : 0U;
                        return;
                    }
                    if (next.is_symbol('<') || type.angles > 0) {
                        name_reader ignored = {};
                        const bool isBase = type.part == header_part::BASES;
                        read_type_arguments(next, type.angles, isBase ? type.base : ignored);
                        if (type.part == header_part::PARAMETERS) {
                            type.parameters = type.arguments;
                        }
                        return;
                    }
                    if (next.is_symbol('{') || next.is_symbol(';')) {
                        end_type(next.is_symbol('{'));
                        return;
                    }
                    if (next.is_symbol('}') || next.is_word("namespace") || ends_header(next)) {
                        mFile.isComplete = false;
                        end_type(false);
                        if (mState.previous.is_symbol(':') || mState.previous.is_symbol(',')) {
                            mState.previous = {};       // else read_body() takes 'next' for a constraint
                        }
                        read_body(next);
                        return;
                    }
                    if (next.is_word("where")) {
                        type.part = header_part::CONSTRAINTS;
                        return;
                    }
                    if (type.part == header_part::PARAMETERS && next.is_symbol(':')) {
                        type.part = header_part::BASES;
                    } else if (type.part == header_part::BASES) {
                        read_base(next);
                    }
                }

                void read_base(const token &next) {
                    type_header &type = mState.type;
                    if (next.is_symbol(',')) {
                        type.declaration.baseNames.push_back(std::exchange(type.base, {}).text);
                    } else if (next.is_symbol(':')) {
                        type.base = {};     // "global::"
                    } else {
                        type.base.read(next);
                    }
                }

                void read_namespace(const token &next) {
                    if (next.is_symbol('{')) {
                        mState.scopes.push_back({scope_kind::NAMESPACE, mState.name.text, false});
                        mState.mode = reading::BODY;
                    } else if (next.is_symbol(';')) {
                        mState.fileNamespace = mState.name.text;
                        mState.mode = reading::BODY;
                    } else {
                        mState.name.read(next);
                    }
                }

                void read_using(const token &next) {
                    if (next.is_symbol(';')) {
                        mState.directive.name = mState.name.text;
                        if (!mState.directive.name.empty()) {
                            mFile.usings.push_back(mState.directive);
                        }
                        mState.mode = reading::BODY;
                    } else if (next.is_symbol('{') || next.is_symbol('}') || next.is_symbol('(')) {
                        mState.mode = reading::BODY;
                        read_body(next);
                    } else if (next.is_symbol('<') || mState.usingAngles > 0) {
                        read_type_arguments(next, mState.usingAngles, mState.name);
                    } else if (next.is_symbol('=')) {
                        mState.directive.alias = std::exchange(mState.name, {}).text;
                    } else if (next.is_symbol(':')) {
                        mState.name = {};
                    } else if (!next.is_word("static") && !next.is_word("unsafe")) {
                        mState.name.read(next);
                    }
                }

                void read_body(const token &next) {
                    if (next.is_symbol('{')) {
                        mState.scopes.push_back({});
                        forget_modifiers();
                    } else if (next.is_symbol('}')) {
                        if (!mState.scopes.empty()) {
                            mState.scopes.pop_back();
                        } else {
                            mFile.isComplete = false;
                        }
                        forget_modifiers();
                    } else if (next.is_symbol(';')) {
                        forget_modifiers();
                    } else if (starts_type(next)) {
                        begin_type(next.is_word("class") && !mState.previous.is_word("record"));
                    } else if (next.is_word("namespace")) {
                        mState.mode = reading::NAMESPACE;
                        mState.name = {};
                    } else if (next.is_word("using") && are_all_namespaces()) {
                        mState.mode = reading::USING;
                        mState.name = {};
                        mState.usingAngles = 0;
                        mState.directive = {};
                        mState.directive.isGlobal = mState.previous.is_word("global");
                    } else if (next.is_name() && mState.previous.is_word("record") && !is_in_block()) {
                        begin_type(false);
                        read_type(next);
                    } else {
                        mState.sawAbstract = mState.sawAbstract || next.is_word("abstract");
                        mState.sawPartial = mState.sawPartial || next.is_word("partial");
                        mState.sawFile = mState.sawFile || next.is_word("file");
                    }
                }

                [[nodiscard]] bool are_all_namespaces() const noexcept {
                    return std::all_of(mState.scopes.begin(), mState.scopes.end(), [](const scope &outer) {
                        return outer.kind == scope_kind::NAMESPACE;
                    });
                }

                // A later declaration can have a different full name in each build. Only namespaces and types
                // contribute to that name. A method's braces can span several conditional regions.
                [[nodiscard]] static bool same_name_scope(const read_state &left, const read_state &right) {
                    if (left.fileNamespace != right.fileNamespace) {
                        return false;
                    }
                    if (left.mode == reading::TYPE || right.mode == reading::TYPE) {
                        if (left.mode != right.mode || own_name(left.type) != own_name(right.type)) {
                            return false;
                        }
                    }
                    if (left.mode == reading::NAMESPACE || right.mode == reading::NAMESPACE) {
                        if (left.mode != right.mode || left.name.text != right.name.text) {
                            return false;
                        }
                    }
                    const auto named = [](const scope &outer) { return outer.kind != scope_kind::BLOCK; };
                    return std::ranges::equal(
                      left.scopes | std::views::filter(named),
                      right.scopes | std::views::filter(named),
                      [](const scope &a, const scope &b) { return a.kind == b.kind && a.name == b.name; }
                    );
                }

                void leave_branch(branch &open) {
                    if (!open.after.has_value()) {
                        open.after = mState;
                        return;
                    }
                    if (!same_name_scope(*open.after, mState)) {
                        mFile.isComplete = false;
                    }
                    if (mState.mode == reading::TYPE) {
                        record(mState);     // its '{' stands behind the #endif
                    }
                }

                void read_branch(token_kind kind) {
                    if (kind == token_kind::BRANCH_START) {
                        mBranches.push_back({mState, std::nullopt});
                        return;
                    }
                    if (mBranches.empty()) {
                        mFile.isComplete = false;
                        return;
                    }
                    branch &open = mBranches.back();
                    leave_branch(open);
                    if (kind == token_kind::BRANCH_NEXT || kind == token_kind::BRANCH_ELSE) {
                        open.hasElse = kind == token_kind::BRANCH_ELSE;
                        mState = open.before;
                        return;
                    }
                    // Without an #else the compiler can also skip the entire region.
                    if (!open.hasElse && !same_name_scope(*open.after, open.before)) {
                        mFile.isComplete = false;
                    }
                    mState = std::move(*open.after);
                    mBranches.pop_back();
                }

            public:
                [[nodiscard]] source_file read(std::string_view text, source_assets *assets = nullptr) {
                    std::vector<asset_token> tokens = {};
                    std::map<usize, std::string> types = {};
                    tokenizer source(text);
                    for (token next = source.read(); next.kind != token_kind::END; next = source.read()) {
                        if (assets != nullptr) {
                            if (mState.mode == reading::TYPE && next.is_symbol('{')) {
                                types.emplace(tokens.size(), full_name(mState, own_name(mState.type)));
                            }
                            tokens.push_back({next.text, next.line, next.is_name()});
                        }
                        if (next.kind == token_kind::LITERAL) {
                            next.text = {};    // literal contents have no bearing on a declaration
                        }
                        if (
                          next.kind == token_kind::BRANCH_START || next.kind == token_kind::BRANCH_NEXT ||
                          next.kind == token_kind::BRANCH_ELSE || next.kind == token_kind::BRANCH_END
                        ) {
                            read_branch(next.kind);
                            continue;
                        }
                        switch (mState.mode) {
                            case reading::BODY: read_body(next); break;
                            case reading::NAMESPACE: read_namespace(next); break;
                            case reading::USING: read_using(next); break;
                            case reading::TYPE: read_type(next); break;
                        }
                        mState.previous = next;
                    }
                    if (mState.mode == reading::TYPE) {
                        record(mState);
                    }
                    mFile.isComplete = mFile.isComplete && source.is_complete() && mState.mode == reading::BODY &&
                      mState.scopes.empty() && mBranches.empty();
                    std::stable_sort(
                      mFile.classes.begin(),
                      mFile.classes.end(),
                      [](const class_declaration &left, const class_declaration &right) {
                          return left.line < right.line;
                      }
                    );
                    if (assets != nullptr) {
                        collect_source_assets(tokens, types, *assets);
                    }
                    return std::move(mFile);
                }
        };

        /*-------------------------------------------------------------------*/
        // Base classes

        constexpr std::string_view SCRIPT_BASE_NAME = "ScriptBehaviour";
        constexpr std::string_view SCRIPT_BASE_FULL_NAME = "Conjure.ScriptBehaviour";

        struct class_part {
            const source_file *file = nullptr;
            const class_declaration *declaration = nullptr;
        };

        enum class verdict : u8 {
            UNKNOWN,
            BEING_ASKED,    // a class that derives from itself ends here
            NO_SCRIPT,
            SCRIPT,
        };

        struct known_class {
            std::vector<class_part> parts = {};
            bool isAbstract = false;
            verdict derives = verdict::UNKNOWN;
        };

        /// <summary>
        /// The name C# code uses: a class in a class is reached with a '.', not with the runtime's '+'.
        /// </summary>
        [[nodiscard]] std::string code_name(std::string_view fullName) {
            std::string out(fullName);
            std::replace(out.begin(), out.end(), '+', '.');
            return out;
        }

        class script_finder {
            private:
                std::map<std::string, known_class, std::less<>> mClasses = {};
                std::vector<const using_directive *> mGlobalUsings = {};

                [[nodiscard]] known_class *find(std::string_view name) {
                    const auto found = mClasses.find(name);
                    return found != mClasses.end() ? &found->second : nullptr;
                }

                [[nodiscard]] bool derives_from_script(known_class &known) {
                    if (known.derives == verdict::UNKNOWN) {
                        known.derives = verdict::BEING_ASKED;
                        const bool derives =
                          std::any_of(known.parts.begin(), known.parts.end(), [this](const class_part &part) {
                              const std::vector<std::string> &bases = part.declaration->baseNames;
                              return std::any_of(bases.begin(), bases.end(), [this, &part](const std::string &base) {
                                  return is_script_base(part, base);
                              });
                          });
                        known.derives = derives ? verdict::SCRIPT : verdict::NO_SCRIPT;
                    }
                    return known.derives == verdict::SCRIPT;
                }

                /// <summary>
                /// The class 'base' means in the types and namespaces around 'part', from the inside out.
                /// </summary>
                [[nodiscard]] known_class *find_around(const class_part &part, std::string_view base) {
                    std::string around = code_name(part.declaration->fullName);
                    while (!around.empty()) {
                        const usize dot = around.rfind('.');
                        around.resize(dot == std::string::npos ? 0 : dot);
                        known_class *found =
                          find(around.empty() ? std::string(base) : std::format("{}.{}", around, base));
                        if (found != nullptr) {
                            return found;
                        }
                    }
                    return nullptr;
                }

                [[nodiscard]] std::vector<const using_directive *> usings_of(const source_file &file) const {
                    std::vector<const using_directive *> usings = mGlobalUsings;
                    for (const using_directive &directive : file.usings) {
                        usings.push_back(&directive);
                    }
                    return usings;
                }

                [[nodiscard]] bool is_script_base(const class_part &part, std::string_view written) {
                    const std::vector<const using_directive *> usings = usings_of(*part.file);
                    std::string base(written);
                    known_class *found = find_around(part, base);
                    if (found == nullptr) {
                        const std::string_view first = written.substr(0, written.find('.'));
                        const auto alias = std::find_if(
                          usings.begin(),
                          usings.end(),
                          [first](const using_directive *directive) { return directive->alias == first; }
                        );
                        if (alias != usings.end()) {
                            base = (*alias)->name + std::string(written.substr(first.size()));
                            found = find(base);
                        }
                    }
                    for (const using_directive *directive : usings) {
                        if (found == nullptr && directive->alias.empty()) {
                            found = find(std::format("{}.{}", directive->name, base));
                        }
                    }
                    if (found != nullptr) {
                        return derives_from_script(*found);
                    }
                    if (base == SCRIPT_BASE_NAME || base == SCRIPT_BASE_FULL_NAME) {
                        return true;
                    }
                    // Game.csproj can hold usings too, which the sources do not show: the name alone decides then.
                    const std::string ending = std::format(".{}", base);
                    return std::any_of(mClasses.begin(), mClasses.end(), [this, &ending](auto &other) {
                        return other.first.ends_with(ending) && derives_from_script(other.second);
                    });
                }

            public:
                explicit script_finder(std::span<const source_file> files) {
                    for (const source_file &file : files) {
                        for (const using_directive &directive : file.usings) {
                            if (directive.isGlobal) {
                                mGlobalUsings.push_back(&directive);
                            }
                        }
                        for (const class_declaration &declaration : file.classes) {
                            known_class &known = mClasses[code_name(declaration.fullName)];
                            known.parts.push_back({&file, &declaration});
                            known.isAbstract = known.isAbstract || declaration.isAbstract;
                        }
                    }
                }

                [[nodiscard]] bool is_script(const class_declaration &declaration) {
                    known_class *known = find(code_name(declaration.fullName));
                    return known != nullptr && !known->isAbstract && !declaration.isGeneric &&
                      !declaration.isFileLocal && derives_from_script(*known);
                }
        };

        /// <summary>
        /// 'text' as UTF-8. The byte order mark of UTF-8 stays.
        /// </summary>
        [[nodiscard]] std::string to_utf8(std::string_view text) {
            constexpr std::string_view LITTLE_ENDIAN_MARK = "\xFF\xFE";
            constexpr std::string_view BIG_ENDIAN_MARK = "\xFE\xFF";
            const bool isLittleEndian = text.starts_with(LITTLE_ENDIAN_MARK);
            if (!isLittleEndian && !text.starts_with(BIG_ENDIAN_MARK)) {
                return std::string(text);
            }
            std::u16string units = {};
            for (usize index = 2; index + 1 < text.size(); index += 2) {
                const u32 low = static_cast<u8>(text[isLittleEndian ? index : index + 1]);
                const u32 high = static_cast<u8>(text[isLittleEndian ? index + 1 : index]);
                units.push_back(static_cast<char16_t>(high << 8U | low));
            }
            return core::str::from_utf16(units);
        }
    }

    source_file read_source(std::string_view text) {
        const std::string source = to_utf8(text);
        return source_reader().read(source);
    }

    source_file read_project_source(const project_script &script) {
        return read_project_source(script, nullptr);
    }

    source_file read_project_source(const project_script &script, source_assets *assets) {
        core::vfs::native_file_system folder(script.file.parent_path(), true);
        const std::u8string name = script.file.filename().generic_u8string();
        const core::result<std::vector<std::byte>> bytes = folder.read_file(std::string(name.begin(), name.end()));
        if (!bytes.has_value()) {
            return {.isComplete = false};
        }
        const std::string_view text = bytes.value().empty() ? std::string_view() :
          std::string_view(reinterpret_cast<const char *>(bytes.value().data()), bytes.value().size());
        const auto source = to_utf8(text);
        source_file file = source_reader().read(source, assets);
        file.isComplete = file.isComplete && script.hash != 0 && core::hash::fnv1a64(text) == script.hash;
        return file;
    }

    void find_script_classes(std::span<source_file> files) {
        script_finder finder(files);
        for (source_file &file : files) {
            for (class_declaration &declaration : file.classes) {
                declaration.isScript = finder.is_script(declaration);
            }
        }
    }

    std::vector<usize> files_of_class(std::span<const source_file> files, std::string_view fullName) {
        const auto declares = [fullName](const class_declaration &declaration) {
            return !declaration.isFileLocal && declaration.fullName == fullName;
        };
        std::vector<usize> found = {};
        bool allPartial = true;
        for (usize index = 0; index < files.size(); ++index) {
            const std::vector<class_declaration> &classes = files[index].classes;
            if (std::ranges::any_of(classes, declares)) {
                found.push_back(index);
            }
            allPartial = allPartial && std::ranges::all_of(classes, [&declares](const class_declaration &declaration) {
                return !declares(declaration) || declaration.isPartial;
            });
        }
        if (found.size() < 2 || !allPartial) {
            return found;
        }
        for (const usize candidate : found) {
            // The class as this part alone would declare it, whole: a script only when the part names the base.
            std::vector<source_file> alone(files.begin(), files.end());
            for (const usize other : found) {
                if (other != candidate) {
                    std::erase_if(alone[other].classes, declares);
                }
            }
            for (class_declaration &declaration : alone[candidate].classes) {
                if (declares(declaration)) {
                    declaration.isAbstract = false;
                    declaration.isGeneric = false;
                }
            }
            find_script_classes(alone);
            const bool isScript = std::ranges::any_of(
              alone[candidate].classes,
              [&declares](const class_declaration &declaration) {
                  return declares(declaration) && declaration.isScript;
              }
            );
            if (isScript) {
                return {candidate};
            }
        }
        // A base from a library is not known as one: the first part that names anything behind its colon.
        for (const usize candidate : found) {
            const bool namesBase = std::ranges::any_of(
              files[candidate].classes,
              [&declares](const class_declaration &declaration) {
                  return declares(declaration) && !declaration.baseNames.empty();
              }
            );
            if (namesBase) {
                return {candidate};
            }
        }
        return {found.front()};
    }
}
