[Engine](../../../engine.md) → [Core](../../core.md)

# Logging and assertions
<!-- doc-template:guide -->

|---|---|
| Name | Logging and assertions |
| Module | Core |
| `#include` | `conjure/core/assert.h`, `conjure/core/log.h` |
| Overview | [Core](../../core.md) |

<!-- doc-content:purpose:start -->
Two tools for two kinds of problem. **Logging** (`conjure/core/log.h`) reports what the program is doing, through
named categories with adjustable levels, to any number of sinks. **Assertions** (`conjure/core/assert.h`) catch
programmer errors (a precondition that can never be false in a correct program) and stop in the debugger. Runtime
failures that a correct program must expect (a missing file, bad input) are neither: they are
[results](errors-and-results.md).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
// game/log_category.h
#include "conjure/core/log.h"

CONJURE_DECLARE_LOG_CATEGORY(LOG_GAME);

// game/log_category.cpp
#include "game/log_category.h"

CONJURE_DEFINE_LOG_CATEGORY(LOG_GAME, "game");

// game/level.cpp
#include "game/log_category.h"

#include "conjure/core/assert.h"

#include <string_view>

void load_level(std::string_view name, int enemyCount) {
    CONJURE_ASSERT(enemyCount >= 0, "enemy count {} must not be negative", enemyCount);
    CONJURE_LOG_INFO(LOG_GAME, "loading {} with {} enemies", name, enemyCount);
    if (enemyCount == 0) {
        CONJURE_LOG_WARN(LOG_GAME, "level {} has no enemies", name);
    }
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Print a message from your system | `CONJURE_LOG_INFO(LOG_GAME, "spawned {} enemies", count)` |
| Give your system its own channel | `CONJURE_DECLARE_LOG_CATEGORY(LOG_GAME);` in a header, `CONJURE_DEFINE_LOG_CATEGORY(LOG_GAME, "game");` in one `.cpp` |
| Hide chatter from one channel | `LOG_GAME.set_level(log_level::WARN)` or `CONJURE_VERIFY(log::set_category_level("game", log_level::WARN))`, which is `false` for an unknown name |
| Hide everything below a level | `log::set_global_level(log_level::INFO)` |
| Write the log to a file | `log::add_sink(std::make_shared<file_log_sink>(path))` |
| Show messages in your own UI | `callback_log_sink` with a lambda |
| Check an invariant | `CONJURE_ASSERT(index < size, "index {} out of range", index)` |
| Check a call that must also run in shipping builds | `CONJURE_VERIFY(device.close())` |
| Mark code that must never execute | `CONJURE_UNREACHABLE()` |
| Catch assertion failures yourself | `set_assert_handler(&my_handler)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Categories

A `log_category` is a named channel with its own minimum level. Categories are global objects that register
themselves on construction, so tools can list and adjust them at runtime (`log::categories()`,
`log::find_category("game")`, `log::set_category_level("game", level)`). `set_category_level` answers `false` for a name
no category has, and the compiler warns when you ignore the answer. The engine's own messages use `LOG_CORE` and one
category per module (`"renderer"`, `"ecs"`,...); your game declares its own the same way.

> [!IMPORTANT]
> Declare a category once in a header (`CONJURE_DECLARE_LOG_CATEGORY(NAME);`) and define it in exactly one source
> file (`CONJURE_DEFINE_LOG_CATEGORY(NAME, "display name");`). The display name is what appears in log lines and
> what `find_category` looks up.

> [!NOTE]
> The engine's own modules declare their categories with `CONJURE_DECLARE_ENGINE_LOG_CATEGORY(NAME);` in their public
> `log_category.h`. It is `CONJURE_DECLARE_LOG_CATEGORY` plus the `CONJURE_API` export attribute, so a game module or
> an executable that links the engine's shared library can log to `LOG_ENGINE`, `LOG_SCENE` and the other engine
> channels. Your own categories, defined in your own binary, use the plain macro.

## Levels

| Level | Macro | Typical use | In Distribution builds |
|---|---|---|---|
| `TRACE` | `CONJURE_LOG_TRACE` | per-frame detail | compiled out |
| `DEBUG` | `CONJURE_LOG_DEBUG` | state changes useful while developing | compiled out |
| `INFO` | `CONJURE_LOG_INFO` | milestones: level loaded, device created | kept |
| `WARN` | `CONJURE_LOG_WARN` | something odd that the program recovered from | kept |
| `ERR` | `CONJURE_LOG_ERROR` | an operation failed | kept |
| `FATAL` | `CONJURE_LOG_FATAL` | the program cannot continue | kept |
| `OFF` | - | as a filter level: silence a category | - |

A message is delivered when its level is at or above both the category's level (`log_category::set_level`) and the
global level (`log::set_global_level`). `log::is_enabled(category, level)` answers that question up front, and the
macros only format the message (with `std::format`) when it will be delivered, so arguments to a filtered message
cost nothing.

> [!NOTE]
> The enumerator is `log_level::ERR`, not `ERROR`: `ERROR` is a Windows macro. The macro is still spelled
> `CONJURE_LOG_ERROR`. `to_string(level)` and `parse_log_level("warn")` convert levels to and from text.

`parse_log_level` is case-insensitive and returns a `std::optional<log_level>`: the level for one of the seven
names `to_string` produces (`"error"` gives `log_level::ERR`, `"off"` gives `log_level::OFF`), and `std::nullopt`
for anything else, the empty string included. An unknown name is therefore never mistaken for a request for
silence:

```cpp
core::result<void> set_game_log_level(std::string_view text) {
    const std::optional<core::log_level> level = core::parse_log_level(text);
    if (!level.has_value()) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "unknown log level '{}'", text);
    }
    LOG_GAME.set_level(*level);
    return {};
}
```

> [!TIP]
> `OFF` parses like any other level. Where it makes no sense (the minimum level of a filter over existing lines,
> for instance), reject it yourself after the parse: `!level.has_value() || *level == core::log_level::OFF`.

## What a message is about

Pass a `log_label` as an argument to name an object in a message. It formats as its text and gives the sinks its
`log_subject` (`log_message::subject`), the object's scene id. The editor's Console uses it to go to the object when
somebody double-clicks the line. `scene::label_of` (`conjure/scene/entity_label.h`) makes the label for an entity:

```cpp
CONJURE_LOG_WARN(LOG_GAME, "entity {} has no spawn point", scene::label_of(world, entity));
// entity 2:1 (Sphere) has no spawn point
```

A message with several labels is about the first one.

## Sinks

Every delivered message goes to every registered `log_sink`. Three are built in:

| Sink | What it does |
|---|---|
| `console_log_sink` | stdout below `WARN`, stderr from `WARN` up, each line flushed as it is written, with ANSI colour on a terminal. One is active by default; `log::set_console_enabled(false)` turns it off |
| `file_log_sink(path, truncate = true)` | writes formatted lines to a file, creating parent directories. The file is emptied first; pass `truncate = false` to append to an existing log. `is_open()` is false when the file could not be opened and messages are then dropped silently |
| `callback_log_sink(callback)` | forwards each `log_message` to a callable (an in-game console, a test) |

`console_log_sink()` chooses colour for each stream on its own: a stream that goes to a terminal gets it, one that is
redirected to a file or a pipe is plain text, and a `NO_COLOR` environment variable that is not empty turns it off for
both. `console_log_sink(true)` and `console_log_sink(false)` force it either way. On Windows the first sink that chooses
on its own turns on the console's escape sequences, and the last one to go turns off what was turned on.

Sinks are added and removed as `std::shared_ptr<log_sink>` so you can keep the handle for removal:

```cpp
#include "conjure/core/log.h"

#include <memory>
#include <string>
#include <vector>

using namespace conjure::core;

class console_panel {
    private:
        std::vector<std::string> mLines = {};
        std::shared_ptr<log_sink> mSink = nullptr;

    public:
        console_panel() {
            mSink = std::make_shared<callback_log_sink>([this](const log_message &message) {
                mLines.push_back(format_log_line(message));
            });
            log::add_sink(mSink);
        }

        ~console_panel() {
            log::remove_sink(mSink);
        }
};
```

`format_log_line(message)` produces the same `"HH:MM:SS.mmm [LEVEL] [category] text"` layout the console and file
sinks use. `log::flush()` flushes every sink; `log::clear_sinks()` removes them all. Adding or removing a sink makes a
new list of sinks, and a message that is being delivered keeps the list it started with. So a sink you just removed may
still get a message that was under way on another thread, and it lives until that call returns.

> [!WARNING]
> `write()` is called from whichever thread logged, possibly from several at once, and without any lock held by the
> logger. A sink must synchronise itself (the example above is only safe if `mLines` is guarded or used from one
> thread). The `std::string_view`s inside a `log_message` are valid only during the `write()` call; copy them if you
> keep the message.

> [!TIP]
> Because the logger holds no lock while delivering, a sink may itself log, or add and remove sinks, from inside
> `write()`. Use that for "log once then unsubscribe" patterns rather than tracking state elsewhere.

## Assertions

| Macro | Checks in Debug / Development | In Distribution |
|---|---|---|
| `CONJURE_ASSERT(condition, fmt, ...)` | yes | removed entirely; the condition is not evaluated |
| `CONJURE_VERIFY(condition, fmt, ...)` | yes | the condition is still evaluated, the check is dropped |
| `CONJURE_FATAL_ASSERT(condition, fmt, ...)` | yes | still checks (memory corruption, data that must be sane) |
| `CONJURE_UNREACHABLE()` | asserts, then aborts | tells the compiler the path is impossible |

The message is optional and uses `std::format` syntax; it is only formatted when the assertion fails. The handler
always receives the condition's text in `assert_info::expression`; `message` is empty when none was given.

```cpp
#include "conjure/core/assert.h"

#include <span>

using namespace conjure;

f32 sample(std::span<const f32> curve, usize index) {
    CONJURE_ASSERT(index < curve.size(), "sample index {} out of range (size {})", index, curve.size());
    return curve[index];
}
```

> [!TIP]
> Never put a call with side effects inside `CONJURE_ASSERT`: it vanishes in Distribution builds and the call with
> it. Use `CONJURE_VERIFY(connection.close())` for "this must succeed, and must also run when shipping".

> [!WARNING]
> A condition that contains an unparenthesised template comma (`is_same_v<A, B>`) must be wrapped in an extra pair
> of parentheses. The macros expand to statements, so they cannot be used at namespace scope; use `static_assert`
> there.

> [!CAUTION]
> In Distribution `CONJURE_UNREACHABLE()` becomes a compiler hint. Reaching it is undefined behaviour, so only mark
> paths that are impossible by construction (the `default` of a `switch` over a fully handled enumeration), never
> paths that bad data could reach.

### The assert handler

When an assertion fails, the active `assert_handler` receives an `assert_info` (expression, file, line, function,
formatted message) and returns an `assert_action`: `BREAK` (break into the debugger, or trap when none is attached),
`CONTINUE` (carry on as if it had passed) or `ABORT` (terminate). The default handler logs a `FATAL` message on
`LOG_CORE` and breaks. `set_assert_handler(handler)` installs a replacement and returns the previous one; passing
`nullptr` restores the default. The handler pointer is atomic, so it may be swapped from any thread.

```cpp
#include "conjure/core/assert.h"

using namespace conjure::core;

assert_action continue_and_count(const assert_info &info) {
    CONJURE_UNUSED(info);
    return assert_action::CONTINUE;
}

void run_without_breaking() {
    const assert_handler previous = set_assert_handler(&continue_and_count);
    // ... code whose assertions should not stop the process ...
    set_assert_handler(previous);
}
```

> [!NOTE]
> Some failures are fatal whatever the handler returns: `CONJURE_UNREACHABLE()`, `result::value()` on an error
> result and the containers' `at()` on a missing element all terminate after reporting, because there is nothing
> valid to continue with.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `CONJURE_DECLARE_LOG_CATEGORY(name);` / `CONJURE_DEFINE_LOG_CATEGORY(name, "display");` | declare / define a category |
| `CONJURE_DECLARE_ENGINE_LOG_CATEGORY(name);` | declare an engine module's category (exported from the engine's shared library) |
| `CONJURE_LOG_TRACE/DEBUG/INFO/WARN/ERROR/FATAL(category, fmt, ...)` | log at a level |
| `CONJURE_LOG(category, level, fmt, ...)` | log at a runtime level |
| `enum class log_level : u8 { TRACE, DEBUG, INFO, WARN, ERR, FATAL, OFF }` | levels |
| `std::string_view to_string(log_level)` / `std::optional<log_level> parse_log_level(std::string_view)` | level names; `nullopt` for an unknown name |
| `log_category::level()` / `set_level(log_level)` / `is_enabled(log_level)` / `name()` | per-category filter |
| `log::set_global_level(log_level)` / `log::global_level()` | global filter |
| `log::is_enabled(const log_category &, log_level)` | would a message be delivered |
| `log::add_sink(std::shared_ptr<log_sink>)` / `remove_sink(...)` / `clear_sinks()` / `flush()` | sink management |
| `log::set_console_enabled(bool)` / `log::console_enabled()` | the default console sink |
| `log::categories()` / `log::find_category(std::string_view)` / `bool log::set_category_level(std::string_view, log_level)` | category registry |
| `struct log_message { level, category, text, timestamp, threadId, file, line }` | what a sink receives |
| `class log_sink { virtual void write(const log_message &) = 0; virtual void flush(); }` | sink base |
| `console_log_sink()` / `console_log_sink(bool useColour)` / `file_log_sink(path, bool truncate = true)` / `callback_log_sink(callback)` | built-in sinks |
| `std::string format_log_line(const log_message &)` | standard line layout |
| `extern log_category LOG_CORE` | the engine's own category |
| `CONJURE_ASSERT(condition, ...)` / `CONJURE_VERIFY(condition, ...)` / `CONJURE_FATAL_ASSERT(condition, ...)` | assertions |
| `CONJURE_UNREACHABLE()` | impossible path |
| `assert_handler set_assert_handler(assert_handler)` / `current_assert_handler()` / `default_assert_handler(info)` | handler control |
| `struct assert_info { expression, file, line, function, message }` / `enum class assert_action { BREAK, CONTINUE, ABORT }` | handler types |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Errors and results](errors-and-results.md): the third tool, for failures a correct program must expect
- C++ guide: [Data types](data-types.md): `CONJURE_ASSERTS_ENABLED` and the build configurations
- C++ guide: [Glossary](../../../project-reference/glossary.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
