---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# log.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/log.h` |
| C++ guides | [Errors and results](guides/errors-and-results.md), [Logging and assertions](guides/logging-and-assertions.md) |

<p>Logging.</p>

## Structs

| File | Description |
|---|---|
| [`log_label`](log/log-label.md) | How a message names its subject, with the subject itself. Formats as its text. |
| [`log_message`](log/log-message.md) | A formatted message delivered to sinks. Views are valid only during the write call. |
| [`log_subject`](log/log-subject.md) | What a message is about, so that whoever shows it can lead there (the editor&#x27;s Console). A message about a file has none: its text names the path. |
| [`std::formatter<conjure::core::log_label>`](log/std-formatter-conjure-core-log-label.md) |  |

## Classes

| File | Description |
|---|---|
| [`callback_log_sink`](log/callback-log-sink.md) | Forwards every message to a callable. Used by the editor console and by tests. The callable is invoked from the logging thread and must be thread-safe. |
| [`console_log_sink`](log/console-log-sink.md) | Writes to stdout (below <code>WARN</code>) and stderr (<code>WARN</code> and above), flushing each complete line. By default only a terminal can get ANSI colours, and <code>NO_COLOR</code> disables them on both streams. On Windows the last automatic sink restores the console modes changed to enable colours. |
| [`file_log_sink`](log/file-log-sink.md) | Writes to a file, created (with parent directories) on construction: emptied first, or appended to when truncate is <code>false</code>. Every line is flushed as it is written, so the file holds each complete line written so far even when the process ends without a shutdown (a crash, a kill); only a line still being written then can be cut short. Writes go to the end of the file, but two sinks over one file can tear or overwrite each other&#x27;s lines (on Windows the C runtime seeks to the end before each write): a file that several owners share in a process goes through <code>log::hold_log_file</code>. A flush per line costs one operating-system write per line. |
| [`log_category`](log/log-category.md) | A named channel with its own minimum level. Instances are global and register themselves so tools can list and adjust categories at runtime. |
| [`log_sink`](log/log-sink.md) | Destination for log messages. The logger calls <code>write()</code> from any thread, possibly concurrently, and without holding its own lock, so a sink must synchronise itself and may safely log or add/remove sinks from inside <code>write()</code>. |

## Enumerations

### `log_level` {#symbol-log-level}

```cpp
enum class log_level : u8 {
    TRACE = 0,
    DEBUG,
    INFO,
    WARN,
    ERR,        // "ERROR" is a Windows macro (wingdi.h); ERR keeps the enum usable everywhere
    FATAL,
    OFF
};
```

## Forward Declarations

### `file_log_sink::state` {#symbol-file-log-sink-state}

```cpp
struct state;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-LOG_TIME_LENGTH"></a><code>LOG_TIME_LENGTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">12</span></code> | How many characters <code>format_log_time</code> writes: &quot;HH:MM:<code>SS.mmm</code>&quot;. |

## Variables

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-LOG_CORE"></a><code>LOG_CORE</code> | <code class="signature"><span class="k">extern</span> <span class="na">CONJURE_<wbr>API</span> <a href="log/log-category.html">log_<wbr>category</a></code> | — | Category used by core itself and by code that has no better home. |

## Functions

### Public

#### `format_log_line` {#function-format-log-line}

<div class="function-declaration" id="function-format-log-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string format_log_line(
    <span class="k">const</span> <a href="log/log-message.html">log_message</a> &amp;message);</code></pre></div>

<p>Formats a message the way the console and file sinks do: &quot;HH:MM:<code>SS.mmm</code> [LEVEL] [category] text&quot;.</p>

#### `format_log_time` {#function-format-log-time}

<div class="function-declaration" id="function-format-log-time-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="types.html#symbol-usize">usize</a> format_log_time(
    std::chrono::system_clock::time_point timestamp,
    std::span&lt;<span class="k">char</span>&gt; out) <span class="k">noexcept</span>;</code></pre></div>

<p>Writes the local wall-clock time of <code>timestamp</code> as <code>format_log_line</code> begins a line, &quot;HH:MM:<code>SS.mmm</code>&quot; (<code>LOG_TIME_LENGTH</code> characters, not terminated), into the front of <code>out</code> and returns how many it wrote: <code>LOG_TIME_LENGTH</code>, or 0 when <code>out</code> is shorter. A time before the epoch is taken to the millisecond below it; one the C library cannot convert to local time (the Windows runtime refuses a time before the epoch) is written as its UTC time of day. Allocates nothing, so a view that shows a message&#x27;s time every frame (the editor&#x27;s console) stays free of allocations.</p>

#### `log::add_sink` {#function-log-add-sink}

<div class="function-declaration" id="function-log-add-sink-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> add_sink(std::shared_ptr&lt;<a href="log/log-sink.html">log_sink</a>&gt; sink);</code></pre></div>

<p>Adds a sink. Sinks are shared so the caller may keep a reference for later removal.</p>

#### `log::categories` {#function-log-categories}

<div class="function-declaration" id="function-log-categories-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;<a href="log/log-category.html">log_category</a> *&gt; categories();</code></pre></div>

<p>Every registered category, in registration order.</p>

#### `log::clear_sinks` {#function-log-clear-sinks}

<div class="function-declaration" id="function-log-clear-sinks-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> clear_sinks();</code></pre></div>

<p>Removes every sink. A log file held with <code>hold_log_file</code> stays open for its holders; the next <code>hold_log_file</code> of it installs it again.</p>

#### `log::console_enabled` {#function-log-console-enabled}

<div class="function-declaration" id="function-log-console-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> console_enabled() <span class="k">noexcept</span>;</code></pre></div>

#### `log::find_category` {#function-log-find-category}

<div class="function-declaration" id="function-log-find-category-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="log/log-category.html">log_category</a> *find_category(std::string_view name);</code></pre></div>

<p>Finds a category by name, or <code>nullptr</code>.</p>

#### `log::flush` {#function-log-flush}

<div class="function-declaration" id="function-log-flush-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> flush();</code></pre></div>

<p>Flushes every sink.</p>

#### `log::global_level` {#function-log-global-level}

<div class="function-declaration" id="function-log-global-level-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="log.html#symbol-log-level">log_level</a> global_level() <span class="k">noexcept</span>;</code></pre></div>

#### `log::hold_log_file` {#function-log-hold-log-file}

<div class="function-declaration" id="function-log-hold-log-file-1"><pre><code><span class="na">CONJURE_API</span> std::shared_ptr&lt;<a href="log/file-log-sink.html">file_log_sink</a>&gt; hold_log_file(<span class="k">const</span> std::filesystem::path &amp;path);</code></pre></div>

<p>Takes a hold on the process&#x27;s sink for the log file at <code>path</code>, installs it and returns it. Every holder of one file shares one <code><a href="log/file-log-sink.html">file_log_sink</a></code>, and a new sink is opened only once the previous one is no longer in use, so two sinks of <code>hold_log_file</code> do not write the file at the same time. One file is the same path once made absolute and normal or, once the file exists, the same file on disk (two spellings on a case-insensitive volume, a hard link, a symbolic link); two spellings of a file that does not exist yet are two files until it does. The file is emptied only the first time the process opens it; a hold after every hold was given back appends, so one process run leaves one file however often its holders come and go (each engine the editor starts holds --log-file for its own run). Every hold is given back with <code>release_log_file</code>. An empty path takes no hold and returns <code>nullptr</code>. A file that cannot be opened still yields a sink, whose <code>is_open()</code> is <code>false</code> and which drops messages while it is held; the next hold after every hold was given back tries to open the file again (and empties it if it opens for the first time).</p>

#### `log::is_enabled` {#function-log-is-enabled}

<div class="function-declaration" id="function-log-is-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_enabled(<span class="k">const</span> <a href="log/log-category.html">log_category</a> &amp;category, <a href="log.html#symbol-log-level">log_level</a> level) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a message at <code>level</code> for <code>category</code> would reach the sinks.</p>

#### `log::release_log_file` {#function-log-release-log-file}

<div class="function-declaration" id="function-log-release-log-file-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> release_log_file(<span class="k">const</span> std::shared_ptr&lt;<a href="log/log-sink.html">log_sink</a>&gt; &amp;sink);</code></pre></div>

<p>Gives back one hold on the sink <code>hold_log_file</code> returned (by the sink, not by path, so a working directory that changed in between does not matter). The last hold removes the sink from the log and flushes it; the file closes once nothing keeps the sink any more (a copy the caller kept, a write in progress on another thread). A sink without a hold, and <code>nullptr</code>, are ignored.</p>

#### `log::remove_sink` {#function-log-remove-sink}

<div class="function-declaration" id="function-log-remove-sink-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> remove_sink(<span class="k">const</span> std::shared_ptr&lt;<a href="log/log-sink.html">log_sink</a>&gt; &amp;sink);</code></pre></div>

<p>Removes a previously added sink. Unknown sinks are ignored.</p>

#### `log::set_category_level` {#function-log-set-category-level}

<div class="function-declaration" id="function-log-set-category-level-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> set_category_level(std::string_view name, <a href="log.html#symbol-log-level">log_level</a> level);</code></pre></div>

<p>Sets a category&#x27;s level by name. Returns <code>false</code> when the category does not exist.</p>

#### `log::set_console_enabled` {#function-log-set-console-enabled}

<div class="function-declaration" id="function-log-set-console-enabled-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_console_enabled(<span class="k">bool</span> enabled);</code></pre></div>

<p>The console sink that exists until disabled. On by default so early messages are never lost; tests turn it off.</p>

#### `log::set_global_level` {#function-log-set-global-level}

<div class="function-declaration" id="function-log-set-global-level-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_global_level(<a href="log.html#symbol-log-level">log_level</a> level) <span class="k">noexcept</span>;</code></pre></div>

<p>Messages below this level are dropped regardless of category.</p>

#### `log::subject_among` {#function-log-subject-among}

<div class="function-declaration" id="function-log-subject-among-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span>... Args&gt; [[<span class="na">nodiscard</span>]] <a href="log/log-subject.html">log_subject</a> subject_among(<span class="k">const</span> Args &amp;...args) <span class="k">noexcept</span>;</code></pre></div>

<p>The subject of the first <code><a href="log/log-label.html">log_label</a></code> among the arguments of a message; none without one.</p>

#### `log::write` {#function-log-write}

<div class="function-declaration" id="function-log-write-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> write( <span class="k">const</span> <a href="log/log-category.html">log_category</a> &amp;category, <a href="log.html#symbol-log-level">log_level</a> level, <span class="k">const</span> <span class="k">char</span> *file, <span class="k">int</span> line, std::string_view text, <span class="k">const</span> <a href="log/log-subject.html">log_subject</a> &amp;subject = {} );</code></pre></div>

<p>Delivers an already formatted message to every sink.</p>

#### `log::write_formatted` {#function-log-write-formatted}

<div class="function-declaration" id="function-log-write-formatted-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span>... Args&gt; <span class="k">void</span> write_formatted( <span class="k">const</span> <a href="log/log-category.html">log_category</a> &amp;category, <a href="log.html#symbol-log-level">log_level</a> level, <span class="k">const</span> <span class="k">char</span> *file, <span class="k">int</span> line, std::format_string&lt;Args...&gt; text, Args &amp;&amp;...args );</code></pre></div>

<p>Formats a message and delivers it with the subject its arguments name (<code>CONJURE_LOG</code>).</p>

#### `parse_log_level` {#function-parse-log-level}

<div class="function-declaration" id="function-parse-log-level-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="log.html#symbol-log-level">log_level</a>&gt; parse_log_level(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>Parses a level name case-insensitively (&quot;warn&quot;, &quot;ERROR&quot;, &quot;Off&quot;). The names are the ones <code>to_string</code> returns, so <code>OFF</code> parses to <code>log_level::OFF</code>. An unknown or empty name returns <code>std::nullopt</code>.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="log.html#symbol-log-level">log_level</a> level) <span class="k">noexcept</span>;</code></pre></div>

<p>Returns the upper-case name of a level (&quot;<code>INFO</code>&quot;).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="add_sink"></a>
<a id="callback_log_sink"></a>
<a id="callback_log_sinkcallback_log_sink"></a>
<a id="callback_log_sinkcallback_log_sink_1"></a>
<a id="callback_log_sinkvoid"></a>
<a id="callback_log_sinkwrite"></a>
<a id="categories"></a>
<a id="clear_sinks"></a>
<a id="console_enabled"></a>
<a id="console_log_sink"></a>
<a id="console_log_sinkconsole_log_sink"></a>
<a id="console_log_sinkconsole_log_sink_1"></a>
<a id="console_log_sinkflush"></a>
<a id="console_log_sinkmusecolour"></a>
<a id="console_log_sinkwrite"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="file_log_sink"></a>
<a id="file_log_sinkfile_log_sink"></a>
<a id="file_log_sinkfile_log_sink_1"></a>
<a id="file_log_sinkflush"></a>
<a id="file_log_sinkis_open"></a>
<a id="file_log_sinkmstate"></a>
<a id="file_log_sinkstate"></a>
<a id="file_log_sinkwrite"></a>
<a id="find_category"></a>
<a id="flush"></a>
<a id="format_log_line"></a>
<a id="global_level"></a>
<a id="internals-and-algorithms"></a>
<a id="is_enabled"></a>
<a id="log_category"></a>
<a id="log_categoryis_enabled"></a>
<a id="log_categorylevel"></a>
<a id="log_categorylog_category"></a>
<a id="log_categorylog_category_1"></a>
<a id="log_categorymlevel"></a>
<a id="log_categorymname"></a>
<a id="log_categoryname"></a>
<a id="log_categoryoperator"></a>
<a id="log_categoryset_level"></a>
<a id="log_core"></a>
<a id="log_level"></a>
<a id="log_leveldebug"></a>
<a id="log_levelerr"></a>
<a id="log_levelfatal"></a>
<a id="log_levelinfo"></a>
<a id="log_leveloff"></a>
<a id="log_leveltrace"></a>
<a id="log_levelwarn"></a>
<a id="log_message"></a>
<a id="log_messagecategory"></a>
<a id="log_messagefile"></a>
<a id="log_messagelevel"></a>
<a id="log_messageline"></a>
<a id="log_messagetext"></a>
<a id="log_messagethreadid"></a>
<a id="log_messagetimestamp"></a>
<a id="log_sink"></a>
<a id="log_sinkflush"></a>
<a id="log_sinklog_sink"></a>
<a id="log_sinklog_sink_1"></a>
<a id="log_sinkoperator"></a>
<a id="log_sinkwrite"></a>
<a id="logadd_sink"></a>
<a id="logcategories"></a>
<a id="logclear_sinks"></a>
<a id="logconsole_enabled"></a>
<a id="logfind_category"></a>
<a id="logflush"></a>
<a id="logglobal_level"></a>
<a id="logis_enabled"></a>
<a id="logremove_sink"></a>
<a id="logset_category_level"></a>
<a id="logset_console_enabled"></a>
<a id="logset_global_level"></a>
<a id="logwrite"></a>
<a id="other-declarations"></a>
<a id="parse_log_level"></a>
<a id="remove_sink"></a>
<a id="set_category_level"></a>
<a id="set_console_enabled"></a>
<a id="set_global_level"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="to_string"></a>
<a id="variables-and-properties"></a>
<a id="write"></a>
<!-- doc-legacy-anchors:end -->
