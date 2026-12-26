---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# script_source.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/script_source.h` |
| C++ guides | N/A |

<p>Which classes a project&#x27;s C# sources declare and which of them are scripts, read from the text alone: the editor needs the answer before anything is compiled, and for sources that do not compile. No C# is evaluated, so every branch of an #if counts.</p>

## Structs

| File | Description |
|---|---|
| [`csharp::class_declaration`](script-source/csharp-class-declaration.md) | One class declaration in a source file. A partial class can have one in each of several files. |
| [`csharp::source_file`](script-source/csharp-source-file.md) | The declarations a source yielded. An unfinished comment, string or scope or an unsupported escape in an identifier makes the list inconclusive. A complete scan makes no promise that the program compiles. |
| [`csharp::using_directive`](script-source/csharp-using-directive.md) | A namespace or an alias in scope when reading base class names. |
| [`script_section_facts`](script-source/script-section-facts.md) | What the sources, build and runtime know about one class. The loaded assembly may predate the sources. A class known only to the compiler or a list that could not be read leaves <code>mayBeMissing</code> <code>false</code>. |

## Enumerations

### `script_section_state` {#symbol-script-section-state}

```cpp
enum class script_section_state : u8 {
    MISSING,
    NO_RUNTIME,
    COMPILING,
    FILE_ERROR,
    BUILD_ERROR,
    LEFT_OUT,
    UNUSABLE,
    CHANGED,
    NOT_RUNNING,
    LOADED,
    NOT_COMPILED,
};
```

What the Inspector, the Console and an export can say about a script entry without running any project code. Only <code>MISSING</code> offers Locate and Remove.

## Forward Declarations

### `project_script` {#symbol-project-script}

```cpp
struct project_script;
```

## Functions

### Public

#### `csharp::files_of_class` {#function-csharp-files-of-class}

<div class="function-declaration" id="function-csharp-files-of-class-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::vector&lt;<a href="../core/types.html#symbol-usize">usize</a>&gt; files_of_class( std::span&lt;<span class="k">const</span> <a href="script-source/csharp-source-file.html">source_file</a>&gt; files, std::string_view fullName );</code></pre></div>

<p>The files, as indices into <code>files</code>, a person means by the class <code>fullName</code>: the one that declares it; of a partial class the first whose part names the script base (abstract and generic classes too), else the first that names any base or interface (a base from a library is not recognised), else the first part. More than one only when several files declare the class whole, which does not compile. A file-local class is left out. Empty when no file declares the class.</p>

#### `csharp::find_script_classes` {#function-csharp-find-script-classes}

<div class="function-declaration" id="function-csharp-find-script-classes-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> find_script_classes(std::span&lt;<a href="script-source/csharp-source-file.html">source_file</a>&gt; files);</code></pre></div>

<p>Sets <code>isScript</code> on each class a script component can name: it derives from <code>Conjure.ScriptBehaviour</code>, directly or through other classes of <code>files</code>, and is neither abstract, generic nor file-local. <code>files</code> are all sources of one project. Each part of a partial class counts, wherever its base is named. A class whose base comes from a library is not recognised, and constructors are not checked: the runtime skips a class without a public one that takes no parameters.</p>

#### `csharp::read_project_source` {#function-csharp-read-project-source}

<div class="function-declaration" id="function-csharp-read-project-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="script-source/csharp-source-file.html">source_file</a> read_project_source(<span class="k">const</span> <a href="project-scripts/project-script.html">project_script</a> &amp;script);</code></pre></div>

<p>The declarations of a project&#x27;s source. An unreadable file or one that no longer matches the asset scan leaves <code>isComplete</code> <code>false</code>, so that neither can make a class appear lost.</p>

#### `csharp::read_source` {#function-csharp-read-source}

<div class="function-declaration" id="function-csharp-read-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="script-source/csharp-source-file.html">source_file</a> read_source(std::string_view text);</code></pre></div>

<p>The classes <code>text</code> declares, those in namespaces, structs, interfaces and other classes too; records are left out, since none can be a script. <code>text</code> is UTF-8, or UTF-16 with a <code><a href="../core/types.html#symbol-byte">byte</a></code> order mark, as the C# compiler takes it. Text that is not valid C# gives what can be read of it.</p>

#### `script_section_status` {#function-script-section-status}

<div class="function-declaration" id="function-script-section-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="script-source.html#symbol-script-section-state">script_section_state</a> script_section_status(
    <span class="k">const</span> <a href="script-source/script-section-facts.html">script_section_facts</a> &amp;facts) <span class="k">noexcept</span>;</code></pre></div>

<p>The most useful status for the person editing or exporting a scene. A build in progress or one that failed cannot establish a class&#x27;s absence. A loaded class can outlive the file it came from.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
