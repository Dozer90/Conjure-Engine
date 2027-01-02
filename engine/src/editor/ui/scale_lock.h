#pragma once

namespace conjure::editor {
    class editor_context;
}

// The lock that scales an object's three axes together (#553): one setting for every object, kept per user
// (editor_user_settings::scaleLock). The Scale tool and the Inspector's Scale row both follow it.

namespace conjure::editor::ui {

    /// <summary>
    /// Whether the axes scale together in this frame: the setting, turned round while Alt is held.
    /// </summary>
    [[nodiscard]] bool scale_locked(editor_context &context) noexcept;

    /// <summary>
    /// Turns the setting round and saves it.
    /// </summary>
    void toggle_scale_lock(editor_context &context);
}
