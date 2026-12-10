---
kind: header
---

[Engine](../../engine.md) → [Core](../core.md)

# runtime_loading.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/runtime_loading.h` |
| API ↗ | [Processes, libraries and images](../../../api/core/system.md) |

<p>The runtime-loading gate. A Distribution build loads code at run time only from the allowlist of runtime-loaded components in tools/portability/runtime_components.json, which links, and each listed component only</p>

## Structs

| File | Description |
|---|---|
| [`runtime_component_listing`](runtime-loading/runtime-component-listing.md) | One runtime component an export lists. <code>file</code> is relative to the exported folder (&quot;modules/game/bin/...&quot;) and empty for a system component, which the operating system or the installed .NET provides; <code>identity</code> is <code>file_identity()</code> of that file, or &quot;system&quot;. |

## Enumerations

### `runtime_component` {#symbol-runtime-component}

```cpp
enum class runtime_component : u8 {
    CSHARP_RUNTIME = 0,         // the .NET host (hostfxr) and through it the game's managed assemblies
    GAME_MODULE = 1,            // a native module the export lists (the game module and its native modules)
    FREETYPE = 2,               // conjure_freetype (doc)
    GRAPHICS_API_LOADER = 3,    // the system's Vulkan loader
    WINDOW_SYSTEM = 4,          // the window-system libraries GLFW loads (X11, Wayland, xkbcommon, ...)
    AUDIO_BACKEND = 5,          // the operating-system audio libraries miniaudio loads (ALSA, PulseAudio, ...)
    COUNT = 6
};
```

The entries of the allowlist of runtime-loaded components that engine code loads itself. The names and order follow tools/portability/runtime_components.json; the window-system libraries of <code>GLFW</code> and the audio backends of miniaudio, which those libraries load from the platform and audio startup, are entries of that list too.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-runtime_loading::SYSTEM_IDENTITY"></a><code>runtime_loading::SYSTEM_IDENTITY</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"system"</span></code> | The identity value of a listed system component. |

## Functions

### Public

#### `runtime_component_from_name` {#function-runtime-component-from-name}

<div class="function-declaration" id="function-runtime-component-from-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="runtime-loading.html#symbol-runtime-component">runtime_component</a>&gt; runtime_component_from_name(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>The component of a name <code><a href="#function-runtime-component-name-1">runtime_component_name</a>()</code> returns; nullopt for any other text.</p>

#### `runtime_component_name` {#function-runtime-component-name}

<div class="function-declaration" id="function-runtime-component-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view runtime_component_name(
    <a href="runtime-loading.html#symbol-runtime-component">runtime_component</a> component) <span class="k">noexcept</span>;</code></pre></div>

<p>The stable name of a component as <code>runtime_components.json</code> and <code>project.json</code> spell it (&quot;<code>game_module</code>&quot;), &quot;&quot; for values outside the enumeration.</p>

#### `runtime_loading::admit` {#function-runtime-loading-admit}

<div class="function-declaration" id="function-runtime-loading-admit-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="result/result.html">result</a>&lt;<span class="k">void</span>&gt; admit(<a href="runtime-loading.html#symbol-runtime-component">runtime_component</a> component, <span class="k">const</span> std::filesystem::path &amp;file);</code></pre></div>

<p>Asks whether <code>component</code> may load <code>file</code> now (the path the loader is about to open, a bare library name for a system library, or empty when a third-party library picks the files itself). Success when the gate is not enforced. Otherwise <code>PERMISSION_DENIED</code> (core) when the startup window is closed, when a listing is installed that does not list the component, when the component is listed as a system component and <code>file</code> lies inside the exported folder, or when the component lists files and <code>file</code> is none of them or its identity differs from the listed one (<code>IO_FAILURE</code> when the file cannot be read for the check). The message names the component, the file and the rule.</p>

#### `runtime_loading::clear_listing` {#function-runtime-loading-clear-listing}

<div class="function-declaration" id="function-runtime-loading-clear-listing-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> clear_listing();</code></pre></div>

<p>Removes the listing (a run from sources): <code>admit()</code> no longer asks for one.</p>

#### `runtime_loading::close_startup_window` {#function-runtime-loading-close-startup-window}

<div class="function-declaration" id="function-runtime-loading-close-startup-window-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> close_startup_window() <span class="k">noexcept</span>;</code></pre></div>

<p>Closes the startup window: from now on <code>admit()</code> refuses every component while the gate is enforced. The runtime host&#x27;s application calls it once its startup ends, whether it succeeded or not.</p>

#### `runtime_loading::file_identity` {#function-runtime-loading-file-identity}

<div class="function-declaration" id="function-runtime-loading-file-identity-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="result/result.html">result</a>&lt;std::string&gt; file_identity(<span class="k">const</span> std::filesystem::path &amp;file);</code></pre></div>

<p>The identity of a file as an export records it: &quot;fnv1a64:&quot; followed by the 16 lower-case hexadecimal digits of the 64-bit FNV-1a hash of its bytes. <code>NOT_FOUND</code> when the file does not exist, <code>IO_FAILURE</code> when it cannot be read.</p>

#### `runtime_loading::has_listing` {#function-runtime-loading-has-listing}

<div class="function-declaration" id="function-runtime-loading-has-listing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> has_listing();</code></pre></div>

<p>True while a listing is installed.</p>

#### `runtime_loading::is_enforced` {#function-runtime-loading-is-enforced}

<div class="function-declaration" id="function-runtime-loading-is-enforced-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_enforced() <span class="k">noexcept</span>;</code></pre></div>

<p>True while <code>admit()</code> applies its conditions.</p>

#### `runtime_loading::is_startup_window_open` {#function-runtime-loading-is-startup-window-open}

<div class="function-declaration" id="function-runtime-loading-is-startup-window-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_startup_window_open() <span class="k">noexcept</span>;</code></pre></div>

<p>True between <code>open_startup_window()</code> and <code>close_startup_window()</code>, and before the first close.</p>

#### `runtime_loading::open_startup_window` {#function-runtime-loading-open-startup-window}

<div class="function-declaration" id="function-runtime-loading-open-startup-window-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> open_startup_window() <span class="k">noexcept</span>;</code></pre></div>

<p>Opens the startup window: components may load until <code>close_startup_window()</code>. The runtime host&#x27;s application calls it before its first startup step, so a second application in the same process starts with an open window.</p>

#### `runtime_loading::set_enforced` {#function-runtime-loading-set-enforced}

<div class="function-declaration" id="function-runtime-loading-set-enforced-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_enforced(<span class="k">bool</span> enforced) <span class="k">noexcept</span>;</code></pre></div>

<p>Turns the gate on or off. On by default in Distribution builds, off otherwise. For tests only: shipped code never calls it (tools/check_portability.py).</p>

#### `runtime_loading::set_listing` {#function-runtime-loading-set-listing}

<div class="function-declaration" id="function-runtime-loading-set-listing-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_listing(std::filesystem::path exportRoot, std::vector&lt;<a href="runtime-loading/runtime-component-listing.html">runtime_component_listing</a>&gt; listed);</code></pre></div>

<p>Installs the components an export lists, relative to its folder <code>exportRoot</code>. From now on <code>admit()</code> admits only listed components, a listed file only at its path below <code>exportRoot</code> and with its identity.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
