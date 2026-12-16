---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# ui_registry.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/ui_registry.h` |
| C++ guides | [UI](guides/index.md), [Store and values](guides/store-and-values.md) |

<p>The project&#x27;s UI registry document, <code>.uiregistry.json</code>: the named instances the runtime creates and registers, the cook root for documents only code names (18.5) and the source of the generated <code>UI.Instances</code>.&lt;Name&gt;. This build creates <code>STARTUP</code> entries when the runtime starts or Play begins, before any script&#x27;s OnCreate; <code>MANUAL</code> entries, profiles and drag types belong to and are refused with <code>UI_NOT_YET_SUPPORTED</code>.</p>

## Structs

| File | Description |
|---|---|
| [`registry_document`](ui-registry/registry-document.md) | A registry document: its registrations in file order. |
| [`registry_entry`](ui-registry/registry-entry.md) | One registration: the name Game code uses, the document as written (&quot;assets://ui/hud.ui.json&quot;) and when it is created. The importer resolves the path to an asset id. |
| [`ui_diagnostic`](ui-registry/ui-diagnostic.md) | One problem found in a UI document: a stable code (&quot;<code>UI_DUPLICATE_NAME</code>&quot;), the file (&quot;assets://ui/project.uiregistry.json&quot;; &quot;&quot; when the reader was given none), the JSON pointer of the value at fault (&quot;/instances/1/name&quot;; &quot;&quot; for the whole document), a 1-based line (its member&#x27;s key; for a value with no key of its own, such as an array item, the line of the member that holds it; 0 when unknown) and a sentence for the game maker. |

## Enumerations

### `registry_create` {#symbol-registry-create}

```cpp
enum class registry_create : u8 {
    STARTUP,    // created (hidden) and registered when the runtime starts or Play begins
    MANUAL      // created by Game code with UI.Create (a; refused when read)
};
```

When a registry entry&#x27;s instance is created.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-REGISTRY_FORMAT"></a><code>REGISTRY_FORMAT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.ui_registry"</span></code> | The registry document&#x27;s &quot;format&quot; value. |
| <a id="variable-REGISTRY_VERSION"></a><code>REGISTRY_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> | The registry schema version this build reads and writes. |

## Functions

### Public

#### `is_registration_name` {#function-is-registration-name}

<div class="function-declaration" id="function-is-registration-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_registration_name(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>True for a name Game code can use as <code>UI.Instances</code>.&lt;Name&gt;: an ASCII letter or <code>&#x27;_&#x27;</code> followed by letters, digits and <code>&#x27;_&#x27;</code>, at most 64 bytes, and not a reserved C# keyword (&quot;class&quot;, &quot;int&quot;), so the generated property compiles without an &#x27;@&#x27;.</p>

#### `parse_registry_document` {#function-parse-registry-document}

<div class="function-declaration" id="function-parse-registry-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="ui-registry/registry-document.html">registry_document</a>&gt; parse_registry_document(
    std::string_view json,
    std::vector&lt;<a href="ui-registry/ui-diagnostic.html">ui_diagnostic</a>&gt; &amp;diagnostics,
    std::string_view file = {});</code></pre></div>

<p>Reads a registry document strictly. <code>diagnostics</code> is cleared, then gets every problem the reader finds, in line order, each naming <code>file</code>; any problem fails the read with <code>DOCUMENT_INVALID</code>, one line per problem. A bad &quot;format&quot; or &quot;version&quot; stops the read there, so the members after it are not checked. Codes: <code>UI_JSON_INVALID</code> (not JSON, with the parser&#x27;s line), <code>UI_SCHEMA</code> (a missing or unknown member, a value of the wrong type, another format or version), <code>UI_REGISTRATION_NAME_INVALID</code> (<code>is_registration_name</code> <code>false</code>), <code>UI_DUPLICATE_NAME</code> (a name used twice), <code>UI_ASSET_PATH_INVALID</code> (not &quot;&lt;mount&gt;://&lt;path&gt;&quot;, or a path with an empty, &quot;.&quot; or &quot;..&quot; segment or a backslash) and <code>UI_NOT_YET_SUPPORTED</code> (&quot;create&quot;: &quot;<code>MANUAL</code>&quot;, &quot;profiles&quot;, &quot;dragTypes&quot;).</p>

#### `write_registry_document` {#function-write-registry-document}

<div class="function-declaration" id="function-write-registry-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string write_registry_document(
    <span class="k">const</span> <a href="ui-registry/registry-document.html">registry_document</a> &amp;document);</code></pre></div>

<p>The canonical text of a registry document: two-space indentation, members in schema order, &quot;create&quot; always written, a final newline. <code>parse_registry_document</code> reads it back equal, and writing that again gives the same bytes. <code>document</code> is assumed valid (names and paths as <code>parse_registry_document</code> accepts them).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
