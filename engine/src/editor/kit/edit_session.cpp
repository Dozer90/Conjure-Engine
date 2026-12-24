#include "editor/kit/edit_session.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/typography.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/log.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// The shared edit session (docs/design/04b_editor_widget_kit.md 3.16.1, graft 4; phase 0 memo, section 1).

namespace conjure::editor::kit {

    namespace {
        /// <summary>
        /// A UTF-8 character has at most three continuation bytes after its lead byte.
        /// </summary>
        constexpr usize MAX_CONTINUATION_BYTES = 3;

        /// <summary>
        /// True for a UTF-8 continuation byte (10xxxxxx): the middle of a character, never its start.
        /// </summary>
        [[nodiscard]] bool continues(char byte) noexcept {
            return (static_cast<u8>(byte) & 0xC0u) == 0x80u;
        }

        /// <summary>
        /// The bytes of 'text' that fit 'capacity' without cutting a character in two: the cut backs up to the start
        /// of the character it would split. Malformed text (a run of continuation bytes) is cut at most three bytes
        /// earlier than the capacity, so it never comes out empty.
        /// </summary>
        [[nodiscard]] usize whole_characters(std::string_view text, usize capacity) noexcept {
            if (text.size() <= capacity) {
                return text.size();
            }
            usize length = capacity;
            usize backed = 0;
            while (length > 0 && backed < MAX_CONTINUATION_BYTES && continues(text[length])) {
                --length;
                ++backed;
            }
            return length;
        }

        /// <summary>
        /// ImGui's resize callback over the session's buffer: it grows to the size ImGui asks (the text and its
        /// terminating zero), never shrinks, and hands its memory back to ImGui.
        /// </summary>
        int resize_buffer(ImGuiInputTextCallbackData *data) {
            if (data->EventFlag != ImGuiInputTextFlags_CallbackResize) {
                return 0;
            }
            std::vector<char> &buffer = *static_cast<std::vector<char> *>(data->UserData);
            if (static_cast<usize>(data->BufSize) > buffer.size()) {
                buffer.resize(static_cast<usize>(data->BufSize), '\0');
            }
            data->Buf = buffer.data();
            data->BufSize = static_cast<int>(buffer.size());
            return 0;
        }

        /// <summary>
        /// While ImGui edits, its own frame must not show (the kit painted the field): no frame colour, no border, the
        /// padding where the kit draws its text, and the field's font. 'hideText' makes ImGui's text and caret
        /// transparent too: the session draws them shaped (the code ligatures).
        /// </summary>
        class edit_style_scope {
            private:
                bool mFont = false;
                bool mText = false;

            public:
                edit_style_scope(const math::vec2 &padding, ImFont *font, u32 textColour, bool hideText) {
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
                    if (hideText) {
                        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(0, 0, 0, 0));
                        mText = true;
                    } else if (textColour != 0) {
                        ImGui::PushStyleColor(ImGuiCol_Text, textColour);
                        mText = true;
                    }
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding.x, padding.y));
                    if (font != nullptr) {
                        ImGui::PushFont(font);
                        mFont = true;
                    }
                }

                ~edit_style_scope() {
                    if (mFont) {
                        ImGui::PopFont();
                    }
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(mText ? 2 : 1);
                }

                edit_style_scope(const edit_style_scope &) = delete;
                edit_style_scope &operator=(const edit_style_scope &) = delete;
                edit_style_scope(edit_style_scope &&) = delete;
                edit_style_scope &operator=(edit_style_scope &&) = delete;
        };
    }

    edit_session::edit_session() = default;

    edit_session::~edit_session() {
        // A context still holding the hook would call into a session that is gone when it shuts down.
        if (mContext != nullptr) {
            ImGui::RemoveContextHook(mContext, mContextHook);
        }
    }

    void edit_session::begin(u32 id, std::string_view text, bool unbounded) {
        follow_context();
        if (mOwner != 0 && mOwner != id) {
            mPendingOwner = mOwner;
            mPendingText.assign(mBuffer.data());
            mPendingInitialText.assign(mInitialText);
            mPendingCut = mCut;
        }
        mOwner = id;
        mUnbounded = unbounded;
        if (unbounded && text.size() + 1 > mBuffer.size()) {
            mBuffer.resize(text.size() + 1, '\0');
        }
        const usize capacity = unbounded ? mBuffer.size() - 1 : EDIT_BUFFER_SIZE - 1;
        const usize length = whole_characters(text, capacity);
        if (length != 0) {
            // An empty view may hold a null pointer (a MIXED field's), and memcpy from null is undefined even for 0.
            std::memcpy(mBuffer.data(), text.data(), length);
        }
        mBuffer[length] = '\0';
        mInitialText.assign(text.substr(0, length));
        mCut = length < text.size();
        if (mCut) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "a kit field's text is {} bytes, more than its edit buffer holds ({}): it is edited read-only and cannot "
              "be changed in the field",
              text.size(),
              capacity
            );
        }
    }

    bool edit_session::collect(u32 id, std::string &text, edit_result &result) {
        if (!has_ended(id)) {
            return false;
        }
        if (mPendingOwner == id) {
            // Compared with the text the displaced edit started from, never with the value: the value may have
            // changed since (undo, the AI protocol), and an edit nobody typed in must not write it back.
            const bool changed = !mPendingCut && mPendingText != mPendingInitialText;
            result.committed = changed;
            result.cancelled = !changed;
            if (changed) {
                text = mPendingText;
            }
            mPendingOwner = 0;
            mPendingText.clear();
            mPendingInitialText.clear();
            mPendingCut = false;
            return true;
        }
        finish(result);
        if (result.committed) {
            text.assign(mBuffer.data());
        }
        return true;
    }

    bool edit_session::has_ended(u32 id) {
        follow_context();
        if (id == 0) {
            return false;
        }
        return mPendingOwner == id || (mOwner == id && !ImGui::TempInputIsActive(id));
    }

    edit_result edit_session::edit(
      const rect &frame,
      u32 id,
      const char *hiddenLabel,
      i32 inputFlags,
      ImFont *font,
      const math::vec2 &padding,
      std::string &text,
      u32 textColour,
      const std::optional<rect> &clip,
      const typography *shaper,
      type_role role
    ) {
        const edit_result result =
          run(frame, id, hiddenLabel, inputFlags, font, padding, textColour, clip, shaper, role);
        if (result.committed) {
            text.assign(mBuffer.data());
        }
        return result;
    }

    std::optional<rect> edit_session::typing_area() const {
        if (mOwner == 0 || mFrame.empty() || ImGui::GetCurrentContext() == nullptr ||
            ImGui::GetActiveID() != mOwner) {
            return std::nullopt;
        }
        return mFrame;
    }

    edit_result edit_session::run(
      const rect &frame,
      u32 id,
      const char *hiddenLabel,
      i32 inputFlags,
      ImFont *font,
      const math::vec2 &padding,
      u32 textColour,
      const std::optional<rect> &clip,
      const typography *shaper,
      type_role role
    ) {
        follow_context();
        edit_result result = {};
        if (id == 0 || mOwner != id) {
            return result;
        }
        // CalcItemSize reads a size of 0 as the default item width and a negative one as the room left on the line, so
        // a frame without area would edit over most of the window: the edit ends as if the field had let go of it.
        if (frame.empty()) {
            if (ImGui::GetActiveID() == id) {
                ImGui::ClearActiveID();
            }
            finish(result);
            return result;
        }
        mFrame = frame;
        i32 flags = inputFlags;
        if (mCut) {
            flags |= ImGuiInputTextFlags_ReadOnly;
        }
        // The code ligatures in the edit (3.16.2): ImGui edits with its text transparent, the session draws it shaped.
        const bool shaped = shaper != nullptr && font != nullptr && shaper->shapes(role) && textColour != 0;
        {
            const edit_style_scope style(padding, font, textColour, shaped);
            const ImRect bounds(ImVec2(frame.min.x, frame.min.y), ImVec2(frame.max.x, frame.max.y));
            const rect shown = clip.value_or(frame);
            // Only the draw list is clipped: the window's clip rectangle, which ImGui's hover test reads, stays as it
            // is, so the click area remains the whole frame.
            ImDrawList &drawList = *ImGui::GetCurrentWindowRead()->DrawList;
            drawList.PushClipRect(ImVec2(shown.min.x, shown.min.y), ImVec2(shown.max.x, shown.max.y), true);
            // The edit is the kit field's own item: the stock-item counter must not count ImGui's report of it.
            detail::enter_kit_submission();
            if (mUnbounded) {
                result.changed = grow_input(frame, id, hiddenLabel, flags);
            } else {
                result.changed = ImGui::TempInputText(
                  bounds,
                  id,
                  hiddenLabel,
                  mBuffer.data(),
                  static_cast<int>(EDIT_BUFFER_SIZE),
                  static_cast<ImGuiInputTextFlags>(flags)
                );
            }
            detail::leave_kit_submission();
            if (shaped) {
                // ImGui's text origin: the frame's corner plus its padding (the style pushed above).
                draw_shaped(*shaper, role, id, frame.min + padding, textColour, frame);
            }
            drawList.PopClipRect();
        }
        if (!ImGui::TempInputIsActive(id)) {
            // Enter ends an edit as a submission; Escape puts the starting text back, which ImGui reports as a change
            // when there was one to put back.
            result.submitted = ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
              ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !result.changed) {
                mEscapedUnchangedFrame = ImGui::GetFrameCount();
            }
            finish(result);
        }
        return result;
    }

    void edit_session::draw_shaped(
      const typography &shaper,
      type_role role,
      u32 id,
      const math::vec2 &origin,
      u32 textColour,
      const rect &clip
    ) const {
        ImGuiWindow *window = ImGui::GetCurrentWindowRead();
        ImFont *font = shaper.font(role);
        if (window == nullptr || font == nullptr) {
            return;
        }
        ImDrawList &drawList = *window->DrawList;
        const ImGuiInputTextState *state = ImGui::GetInputTextState(id);
        const bool active = state != nullptr && ImGui::TempInputIsActive(id);
        // What ImGui shows: its own copy of the text while it edits (the buffer is written back as it changes), the
        // buffer itself for a read-only edit and once the edit ended.
        std::string_view text(mBuffer.data());
        usize caret = text.size() + 1;
        f32 scroll = 0.0f;
        if (active) {
            if ((state->Flags & ImGuiInputTextFlags_ReadOnly) == 0 && state->TextA.Data != nullptr) {
                text = std::string_view(state->TextA.Data, static_cast<usize>(std::max(0, state->TextLen)));
            }
            caret = static_cast<usize>(std::clamp(state->GetCursorPos(), 0, static_cast<int>(text.size())));
            scroll = state->Scroll.x;
        }
        const math::vec2 at(origin.x - scroll, origin.y);
        shaper.draw_edit(&drawList, role, at, textColour, text, caret, clip);
        if (!active) {
            return;
        }
        // The caret where InputTextEx puts it (one line: its offset is the advance of the text before it, the line's
        // bottom one font size down), while its blink shows it.
        const ImGuiIO &io = ImGui::GetIO();
        const bool shown = !io.ConfigInputTextCursorBlink || state->CursorAnim <= 0.0f ||
          std::fmod(state->CursorAnim, 1.20f) <= 0.80f;
        if (!shown) {
            return;
        }
        const f32 size = font->FontSize;
        f32 offset = 0.0f;
        const char *cursor = text.data();
        const char *end = text.data() + std::min(caret, text.size());
        while (cursor < end) {
            unsigned int character = 0;
            const int decoded = ImTextCharFromUtf8(&character, cursor, end);
            if (decoded <= 0) {
                break;
            }
            offset += font->GetCharAdvance(static_cast<ImWchar>(character));
            cursor += decoded;
        }
        const ImVec2 bottom = ImTrunc(ImVec2(at.x + offset, at.y + size));
        const ImRect line(bottom.x, bottom.y - size + 0.5f, bottom.x + 1.0f, bottom.y - 1.5f);
        const ImRect bounds(ImVec2(clip.min.x, clip.min.y), ImVec2(clip.max.x, clip.max.y));
        if (line.Overlaps(bounds)) {
            drawList.AddLine(line.Min, line.GetBL(), textColour);
        }
    }

    std::string_view edit_session::buffer() const noexcept {
        return std::string_view(mBuffer.data());
    }

    bool edit_session::escaped_unchanged_this_frame() const noexcept {
        return ImGui::GetCurrentContext() != nullptr && mEscapedUnchangedFrame == ImGui::GetFrameCount();
    }

    void edit_session::begin_drag(u32 id, f64 start) noexcept {
        follow_context();
        mDragOwner = id;
        mDragStart = start;
        mIntegerDragStart = 0;
    }

    void edit_session::begin_drag(u32 id, i64 start) noexcept {
        follow_context();
        mDragOwner = id;
        mDragStart = 0.0;
        mIntegerDragStart = start;
    }

    void edit_session::end_drag() noexcept {
        mDragOwner = 0;
        mDragStart = 0.0;
        mIntegerDragStart = 0;
    }

    void edit_session::reset() noexcept {
        mOwner = 0;
        mPendingOwner = 0;
        mBuffer[0] = '\0';
        mInitialText.clear();
        mPendingText.clear();
        mPendingInitialText.clear();
        mCut = false;
        mPendingCut = false;
        mUnbounded = false;
        mEscapedUnchangedFrame = -1;
        end_drag();
    }

    void edit_session::finish(edit_result &result) {
        const bool changed = !mCut && mInitialText != mBuffer.data();
        result.committed = changed;
        result.cancelled = !changed;
        mOwner = 0;
        mCut = false;
    }

    void edit_session::follow_context() noexcept {
        ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == mContext) {
            return;
        }
        // Another live context: the one followed so far still exists (its hook would have cleared mContext
        // otherwise) and lets go of its hook, so switching back and forth between two contexts adds no hooks.
        if (mContext != nullptr) {
            ImGui::RemoveContextHook(mContext, mContextHook);
        }
        reset();
        mContext = nullptr;
        mContextHook = 0;
        if (current == nullptr) {
            return;
        }
        // An address can come back: a context made where one was destroyed while an edit was open would compare
        // equal to it, so the old context's shutdown, not a pointer comparison, is what ends that edit.
        ImGuiContextHook hook = {};
        hook.Type = ImGuiContextHookType_Shutdown;
        hook.Callback = &edit_session::context_shutdown;
        hook.UserData = this;
        mContextHook = ImGui::AddContextHook(current, &hook);
        mContext = current;
    }

    bool edit_session::grow_input(const rect &frame, u32 id, const char *hiddenLabel, i32 flags) {
        // TempInputText's steps (imgui_widgets.cpp, 1.91.9b), with the resize callback it does not pass: on the first
        // frame the active id is cleared so InputTextEx takes it back, and the temporary input is marked as this id's.
        ImGuiContext &context = *ImGui::GetCurrentContext();
        const bool init = context.TempInputId != id;
        if (init) {
            ImGui::ClearActiveID();
        }
        context.CurrentWindow->DC.CursorPos = ImVec2(frame.min.x, frame.min.y);
        context.LastItemData.ItemFlags |= ImGuiItemFlags_AllowDuplicateId;
        const ImGuiInputTextFlags grown = static_cast<ImGuiInputTextFlags>(flags) | ImGuiInputTextFlags_MergedItem |
          ImGuiInputTextFlags_CallbackResize;
        const bool changed = ImGui::InputTextEx(
          hiddenLabel,
          nullptr,
          mBuffer.data(),
          static_cast<int>(mBuffer.size()),
          ImVec2(frame.width(), frame.height()),
          grown,
          &resize_buffer,
          &mBuffer
        );
        if (init) {
            CONJURE_ASSERT(context.ActiveId == id, "an unbounded edit's InputTextEx took the active id");
            context.TempInputId = context.ActiveId;
        }
        return changed;
    }

    void edit_session::context_shutdown(ImGuiContext *context, ImGuiContextHook *hook) {
        (void) context;
        edit_session *session = static_cast<edit_session *>(hook->UserData);
        session->reset();
        session->mContext = nullptr;
        session->mContextHook = 0;
    }
}
