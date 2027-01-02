---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [user_settings.h](../user-settings.md)

# editor_user_settings
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/user_settings.h` |
| Source File Path | `engine/src/editor/core/user_settings.cpp` |
| C++ guides | [Fonts and code ligatures](../guides/fonts.md), [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md), [Themes](../guides/themes.md) |

## Syntax

```cpp
struct editor_user_settings
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">activeTheme</code></td><td><code class="signature">std::string</code></td><td><code class="signature">std::<wbr>string(DEFAULT_<wbr>THEME_<wbr>NAME)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">assetsView</code></td><td><code class="signature"><a href="../user-settings.html#symbol-assets-view">assets_view</a></code></td><td><code class="signature">assets_<wbr>view::<wbr>LIST</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">boxSelection</code></td><td><code class="signature"><a href="../user-settings.html#symbol-box-selection">box_selection</a></code></td><td><code class="signature">box_<wbr>selection::<wbr>ENCOMPASS</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">check<wbr>Game<wbr>Startup</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">code<wbr>Ligatures</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">colourForm</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"rgba"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">columnWidths</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>string,<wbr> f32,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">console<wbr>Levels</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>CONSOLE_<wbr>LEVELS</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">export<wbr>Targets</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">gpu<wbr>Validation</code></td><td><code class="signature"><a href="../../../engine/engine/engine-config.html#symbol-gpu-validation-level">engine::<wbr>gpu_<wbr>validation_<wbr>level</a></code></td><td><code class="signature">engine::<wbr>gpu_<wbr>validation_<wbr>level::<wbr>OFF</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">graphics<wbr>Backend</code></td><td><code class="signature"><a href="../../../engine/engine/engine-config.html#symbol-rhi-backend-choice">engine::<wbr>rhi_<wbr>backend_<wbr>choice</a></code></td><td><code class="signature">engine::<wbr>rhi_<wbr>backend_<wbr>choice::<wbr>AUTO</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">group<wbr>Duplicates</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">match<wbr>Game<wbr>Exposure</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">new<wbr>Project<wbr>Location</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ortho<wbr>On<wbr>Axis<wbr>Select</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">picture<wbr>Checker</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">picture<wbr>Frames</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">precise<wbr>Intersect</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">previews</code></td><td><code class="signature"><a href="game-previews.html">game_previews</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">recent<wbr>Projects</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="recent-project.html">recent_<wbr>project</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">recompile<wbr>Scripts<wbr>After<wbr>Ui</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rotationForm</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"angles"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">same<wbr>Size<wbr>Icons</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scaleLock</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scene<wbr>Icon<wbr>Size</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">100</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">showOnPlay</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">smooth<wbr>View<wbr>Change</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">spriteClips</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">uiScale</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_UI_SCALE</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">undoSizeMib</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>UNDO_<wbr>SIZE_<wbr>MIB</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">undoSteps</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">DEFAULT_<wbr>UNDO_<wbr>STEPS</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">valueForms</code></td><td><code class="signature">std::<wbr>map&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">warn<wbr>Unrecorded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="editor-user-settings.html">editor_user_settings</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
