#pragma once

#include "conjure/core/api.h"

// COM on the calling thread for the length of a scope (Windows; nothing on other systems). A thread of the
// engine's own, such as a job worker, has no COM set up, and an operating-system service that needs it (opening
// an audio device through WASAPI) may not set it up either.

namespace conjure::core {

    /// <summary>
    /// Sets up COM on the calling thread, multithreaded, and takes it back when the scope ends. A thread that
    /// already has COM keeps the mode it has: with the same mode the scope nests, with the other one it does
    /// nothing. Destroy it on the thread that made it, before any scope made earlier on that thread. Does nothing
    /// outside Windows.
    /// </summary>
    class CONJURE_API com_scope {
        private:
            bool mEntered = false;

        public:
            com_scope() noexcept;
            ~com_scope();

            com_scope(const com_scope &) = delete;
            com_scope &operator=(const com_scope &) = delete;

        public:
            /// <summary>
            /// True when the scope set COM up or nested in the same mode, and so has something to take back. False
            /// when the thread already had the other mode, when COM could not be set up, and outside Windows.
            /// </summary>
            [[nodiscard]] bool entered() const noexcept;
    };
}
