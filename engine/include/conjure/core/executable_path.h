#pragma once

#include "conjure/core/api.h"

#include <filesystem>

// Where the running program lives. The engine finds its built-in content (engine://), the shader index, the managed
// SDK, the runtime components and the engine plugins beside it (docs/design/06_engine_loop.md 3.4 steps 5, 7 and 15),
// and conjure_runtime finds the project.json of an exported game there.

namespace conjure::core {

    /// <summary>
    /// The directory of the running executable, however long its path. The current directory, with a WARN in the
    /// log, when the platform cannot say. On Windows a program started by an extended-length path gets its
    /// directory in that form, with the prefix. Callable from any thread.
    /// </summary>
    [[nodiscard]] CONJURE_API std::filesystem::path executable_directory();
}
