---
kind: header
---

[Engine](../../engine.md) → [Platform](../platform.md)

# user_directories.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/platform/user_directories.h` |
| C++ guides | [Platform: windows, input and events](guides/index.md) |

<p>Per-user folders of the operating system. The editor keeps its per-user preferences in the first one: the active theme, the user themes and the recent projects. The second one is where it offers to put a person&#x27;s first project.</p>

## Functions

### Public

#### `user_config_directory` {#function-user-config-directory}

<div class="function-declaration" id="function-user-config-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::filesystem::path&gt; user_config_directory();</code></pre></div>

<p>The folder for Conjure&#x27;s per-user configuration: %APPDATA%/Conjure on Windows (USERPROFILE/AppData/Roaming when APPDATA is unset), $<code>XDG_CONFIG_HOME</code>/conjure on Linux (~/.config/conjure when the variable is unset, empty or relative, as the XDG Base Directory specification asks) and ~/Library/Application Support/Conjure on macOS, where the home folder is $<code>HOME</code> or, when that is unset or relative, the user database&#x27;s entry. The path is absolute and lexically normal; the folder is not created and may not exist yet. <code>NOT_FOUND</code> when no absolute home or application-data folder can be found. Main thread only: it reads the process environment, which another thread could be changing.</p>

#### `user_documents_directory` {#function-user-documents-directory}

<div class="function-declaration" id="function-user-documents-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::filesystem::path&gt; user_documents_directory();</code></pre></div>

<p>The folder a person keeps their own files in: the Documents folder on Windows, wherever the person moved it (USERPROFILE/Documents when the system names none), ~/Documents on macOS, and the home folder itself on Linux, whose systems name such a folder in the person&#x27;s language or not at all. The home folder is the one of <code><a href="#function-user-config-directory-1">user_config_directory</a>()</code>. The path is absolute and lexically normal; the folder may not exist. <code>NOT_FOUND</code> when no such folder can be found. Main thread only, for the same reason.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
