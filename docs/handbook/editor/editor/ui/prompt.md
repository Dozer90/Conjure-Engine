---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# prompt.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/prompt.h` |
| C++ guides | [The editor](../guides/index.md), [The widget kit](../guides/widget-kit.md), [The workspace UI](../guides/workspace-ui.md) |

<p>Declarations for <code>prompt.h</code>.</p>

## Structs

| File | Description |
|---|---|
| [`ui::content_box`](prompt/ui-content-box.md) | How a content box places what is added to it: in this many columns, filled from left to right (a subtitle takes a whole row), with its text at the left, in the middle or at the right of a column. A box with more than <code>visibleRows</code> lines scrolls. |
| [`ui::prompt::button`](prompt/ui-prompt-button.md) |  |
| [`ui::prompt::line`](prompt/ui-prompt-line.md) |  |
| [`ui::prompt::placement`](prompt/ui-prompt-placement.md) | Where the lines of a box are, from the top of its content. It stays with the box, so a prompt that is kept measures its texts once. |
| [`ui::prompt_icon`](prompt/ui-prompt-icon.md) | An icon of the kit&#x27;s registry and its colour: beside a prompt&#x27;s title, or in front of a name. |
| [`ui::prompt_log_action`](prompt/ui-prompt-log-action.md) | An optional button below a log entry that has a remedy. |
| [`ui::prompt_option`](prompt/ui-prompt-option.md) | One choice of a prompt&#x27;s dropdown. |
| [`ui::prompt_step`](prompt/ui-prompt-step.md) | One step of something that takes a while (<code>prompt::add_step</code>). |
| [`ui::prompts::broken_reference`](prompt/ui-prompts-broken-reference.md) |  |
| [`ui::prompts::deletion`](prompt/ui-prompts-deletion.md) |  |
| [`ui::prompts::moving`](prompt/ui-prompts-moving.md) |  |
| [`ui::prompts::recovered_file`](prompt/ui-prompts-recovered-file.md) |  |
| [`ui::prompts::recovery`](prompt/ui-prompts-recovery.md) |  |
| [`ui::string_builder::piece`](prompt/ui-string-builder-piece.md) |  |

## Classes

| File | Description |
|---|---|
| [`ui::prompt`](prompt/ui-prompt.md) | One plain prompt for every question and message of the editor: a title with an optional icon, lines of text, boxes of content, fields and buttons, in the order they are added. Give it to <code>editor_workspace::show()</code> to ask once. A caller whose question changes while it is up (a list that grows, a button that waits for a choice) makes it again every frame and draws it itself: <code>kit::open_popup(key)</code>, then <code>draw(key)</code> in every frame. Then its callbacks change the caller&#x27;s own values. A list that can get long belongs in a prompt of its own that the caller keeps (<code>add_content</code>). |
| [`ui::string_builder`](prompt/ui-string-builder.md) | One line of text for a prompt, put together from pieces: plain words, words that stand out, and references to assets, each an icon and the file&#x27;s name. Any text converts to one. |

## Enumerations

### `ui::button_look` {#symbol-ui-button-look}

```cpp
enum class button_look : u8 {
    PLAIN = 0,
    PRIMARY,
    DESTRUCTIVE
};
```

How a prompt&#x27;s button looks and what the keyboard may do with it. Enter presses the <code>PRIMARY</code> one. A <code>DESTRUCTIVE</code> one is red and only a click presses it. Escape presses the last <code>PLAIN</code> one, or without one the <code>PRIMARY</code> one.

### `ui::prompt::line_kind` {#symbol-ui-prompt-line-kind}

```cpp
enum class line_kind : u8 {
    WORDS = 0,
    SUBTITLE,
    DROPDOWN,
    CHECKBOX,
    TEXT_FIELD,
    CELL,
    PROGRESS,
    STEP,
    WIDGETS,
    BOX,
    CONTENT
};
```

### `ui::prompt_subject` {#symbol-ui-prompt-subject}

```cpp
enum class prompt_subject : u8 {
    FILE = 0,
    FOLDER,
    ASSET,
    SCENE,
    SCRIPT,
    ENTITY,
    THEME,
    LAYOUT
};
```

What a ready-made prompt is about, for its words.

### `ui::step_state` {#symbol-ui-step-state}

```cpp
enum class step_state : u8 {
    WAITING = 0,
    RUNNING,
    DONE,
    FAILED
};
```

## Type Aliases

### `ui::prompt_action` {#symbol-ui-prompt-action}

```cpp
using prompt_action = std::function<bool()>;
```

What a button does. It returns whether the prompt closes.

## Forward Declarations

### `ui::prompt::drawing` {#symbol-ui-prompt-drawing}

```cpp
struct drawing;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-ui::icons::FAILED"></a><code>ui::icons::FAILED</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{<span class="s">"asset.problem"</span>,<wbr> kit::<wbr>colour_<wbr>token::<wbr>ERR}</code> |  |
| <a id="variable-ui::icons::FOLDER"></a><code>ui::icons::FOLDER</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{<span class="s">"asset.folder"</span>}</code> |  |
| <a id="variable-ui::icons::IMPORTANT"></a><code>ui::icons::IMPORTANT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{<span class="s">"asset.problem"</span>,<wbr> kit::<wbr>colour_<wbr>token::<wbr>WARNING}</code> |  |
| <a id="variable-ui::icons::NONE"></a><code>ui::icons::NONE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{}</code> |  |
| <a id="variable-ui::icons::SCENE"></a><code>ui::icons::SCENE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{<span class="s">"tile.scene"</span>}</code> |  |
| <a id="variable-ui::icons::SCRIPT"></a><code>ui::icons::SCRIPT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="prompt/ui-prompt-icon.html">prompt_<wbr>icon</a></code> | <code class="signature">{<span class="s">"tile.script"</span>}</code> |  |

## Functions

### Public

#### `ui::icons::of_asset` {#function-ui-icons-of-asset}

<div class="function-declaration" id="function-ui-icons-of-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt-icon.html">prompt_icon</a> of_asset(std::string_view path) <span class="k">noexcept</span>;</code></pre></div>

<p>The icon the Assets panel shows for a file with this name, told by its ending. A name without one is a folder.</p>

#### `ui::prompts::broken_reference_prompt` {#function-ui-prompts-broken-reference-prompt}

<div class="function-declaration" id="function-ui-prompts-broken-reference-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt.html">prompt</a> broken_reference_prompt(<a href="prompt/ui-prompts-broken-reference.html">broken_reference</a> request);</code></pre></div>

#### `ui::prompts::delete_prompt` {#function-ui-prompts-delete-prompt}

<div class="function-declaration" id="function-ui-prompts-delete-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt.html">prompt</a> delete_prompt(<a href="prompt/ui-prompts-deletion.html">deletion</a> request);</code></pre></div>

#### `ui::prompts::message_prompt` {#function-ui-prompts-message-prompt}

<div class="function-declaration" id="function-ui-prompts-message-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt.html">prompt</a> message_prompt( std::string_view title, <a href="prompt/ui-string-builder.html">string_builder</a> text, <a href="prompt/ui-prompt-icon.html">prompt_icon</a> icon = icons::NONE );</code></pre></div>

<p>A message with one button that closes it.</p>

#### `ui::prompts::move_prompt` {#function-ui-prompts-move-prompt}

<div class="function-declaration" id="function-ui-prompts-move-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt.html">prompt</a> move_prompt(<a href="prompt/ui-prompts-moving.html">moving</a> request);</code></pre></div>

#### `ui::prompts::recovery_prompt` {#function-ui-prompts-recovery-prompt}

<div class="function-declaration" id="function-ui-prompts-recovery-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="prompt/ui-prompt.html">prompt</a> recovery_prompt(<a href="prompt/ui-prompts-recovery.html">recovery</a> request);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="variable-ui::icons::PROJECT"></a>
<!-- doc-legacy-anchors:end -->
