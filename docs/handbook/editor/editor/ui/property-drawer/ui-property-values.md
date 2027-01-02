---
kind: struct
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [property_drawer.h](../property-drawer.md)

# ui::property_values
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/property_drawer.h` |
| Source File Path | `engine/src/editor/ui/property_drawer.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
struct property_values
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">cameraFields</code></td><td><code class="signature">std::<wbr>span&lt;<wbr><span class="k">const</span> std::<wbr>string_<wbr>view&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">chooseForm</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(std::<wbr>string_<wbr>view key,<wbr> std::<wbr>string_<wbr>view form)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">colour<wbr>Default</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature"><span class="s">"rgba"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">defaults</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../../engine/core/json/document/json-document.html">core::<wbr>json::<wbr>document</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">disable<wbr>Fields</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">fits</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(<span class="k">const</span> <a href="ui-property-field.html">property_<wbr>field</a> &amp;field,<wbr> <span class="k">const</span> <a href="../../../../engine/core/json/value/json-value.html">core::<wbr>json::<wbr>value</a> &amp;value)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">form</code></td><td><code class="signature">std::<wbr>function&lt;<wbr>std::<wbr>string_<wbr>view(std::<wbr>string_<wbr>view key)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">formScope</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">preparePaste</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(<span class="k">const</span> <a href="ui-property-field.html">property_<wbr>field</a> &amp;,<wbr> <a href="../../../../engine/core/json/document/json-document.html">core::<wbr>json::<wbr>document</a> &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">priorityList</code></td><td><code class="signature">std::string *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reset</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(<span class="k">const</span> <a href="ui-property-field.html">property_<wbr>field</a> &amp;field)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">rotation<wbr>Default</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">VALUE_<wbr>FORM_<wbr>ANGLES</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scaleLock</code></td><td><code class="signature"><a href="ui-proportion-lock.html">proportion_lock</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">selection</code></td><td><code class="signature"><a href="../property-drawer.html">inspector_values</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
