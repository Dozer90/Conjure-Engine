#pragma once

#include "conjure/core/api.h"

// Whether the person asked the system for less motion: Windows' "Animation effects" switched off. A picture that only
// moves to explain something then shows its last moment, still. The other systems have no single place to ask, so
// there the answer is no.
//
//   const bool still = platform::reduced_motion();

namespace conjure::platform {

    /// <summary>
    /// The system's setting at this moment; false where there is none or it can't be read. Cheap, but not for every
    /// frame: ask when something starts to move.
    /// </summary>
    [[nodiscard]] CONJURE_API bool reduced_motion() noexcept;
}
