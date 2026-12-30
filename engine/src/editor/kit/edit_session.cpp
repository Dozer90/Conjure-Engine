#include "editor/kit/edit_session.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/text/accents.h"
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

        constexpr f32 CARET_PERIOD = 1.20f;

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
        /// What ImGui's callback needs of the edit that runs.
        /// </summary>
        struct edit_callback_data {
            std::vector<char> *buffer = nullptr;
            const typography *shaper = nullptr;
            type_role role = type_role::BODY;
            bool drawn = false;                 // the session draws the text itself this frame
        };

        /// <summary>
        /// ImGui's callback over the session's buffer. A resize: the buffer grows to the size ImGui asks (the text
        /// and its terminating zero), never shrinks, and hands its memory back to ImGui. An edit: the new text's
        /// glyphs are added before ImGui measures it, and when it now holds accents apart from their letters, ImGui's
        /// text and caret turn transparent for the rest of the frame (edit_style_scope puts the colour back), since
        /// the session draws them.
        /// </summary>
        int edit_callback(ImGuiInputTextCallbackData *data) {
            edit_callback_data &edit = *static_cast<edit_callback_data *>(data->UserData);
            if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
                std::vector<char> &buffer = *edit.buffer;
                if (static_cast<usize>(data->BufSize) > buffer.size()) {
                    buffer.resize(static_cast<usize>(data->BufSize), '\0');
                }
                data->Buf = buffer.data();
                data->BufSize = static_cast<int>(buffer.size());
                return 0;
            }
            if (data->EventFlag == ImGuiInputTextFlags_CallbackEdit && edit.shaper != nullptr) {
                const std::string_view text(data->Buf, static_cast<usize>(std::max(0, data->BufTextLen)));
                edit.shaper->prepare(edit.role, text);
                if (!edit.drawn && text::holds_accents(text)) {
                    ImGui::GetStyle().Colors[ImGuiCol_Text].w = 0.0f;
                    edit.drawn = true;
                }
            }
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

    edit_session::scene_scope::scene_scope(edit_session &session, bool scene) noexcept :
        mSession(session),
        mPrevious(session.mInScene) {
        mSession.mInScene = scene;
    }

    edit_session::scene_scope::~scene_scope() {
        mSession.mInScene = mPrevious;
    }

    void edit_session::begin(u32 id, std::string_view text, bool unbounded) {
        follow_context();
        if (mOwner != 0 && mOwner != id) {
            mPendingOwner = mOwner;
            mPendingInScene = mOwnerInScene;
            mPendingText.assign(mBuffer.data());
            mPendingInitialText.assign(mInitialText);
            mPendingCut = mCut;
        }
        mOwner = id;
        mOwnerInScene = mInScene;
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
            clear_pending();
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
        // The code ligatures and the accents stored apart (3.16.2): ImGui edits with its text transparent, the session
        // draws it. The starting text counts too: Escape brings it back.
        const typography *drawer = font != nullptr && textColour != 0 ? shaper : nullptr;
        bool drawn = false;
        if (drawer != nullptr) {
            const std::string_view text(mBuffer.data());
            drawer->prepare(role, text);
            drawn = drawer->shapes(role) || text::holds_accents(text) || text::holds_accents(mInitialText);
        }
        {
            const edit_style_scope style(padding, font, textColour, drawn);
            const rect shown = clip.value_or(frame);
            // Only the draw list is clipped: the window's clip rectangle, which ImGui's hover test reads, stays as it
            // is, so the click area remains the whole frame.
            ImDrawList &drawList = *ImGui::GetCurrentWindowRead()->DrawList;
            drawList.PushClipRect(ImVec2(shown.min.x, shown.min.y), ImVec2(shown.max.x, shown.max.y), true);
            // The edit is the kit field's own item: the stock-item counter must not count ImGui's report of it.
            detail::enter_kit_submission();
            result.changed = input(frame, id, hiddenLabel, flags, drawer, role, drawn);
            detail::leave_kit_submission();
            if (drawn) {
                // ImGui's text origin: the frame's corner plus its padding (the style pushed above).
                draw_shaped(*drawer, role, id, frame.min + padding, textColour, frame);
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
          std::fmod(state->CursorAnim, CARET_PERIOD) <= 0.80f;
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

    void edit_session::hold_number(u32 id) noexcept {
        follow_context();
        mHeldNumber = id;
        mHeldNumberFrame = ImGui::GetFrameCount();
    }

    void edit_session::hold_track(u32 id, track_hold hold, std::optional<f32> grab) noexcept {
        follow_context();
        mTrackItem = id;
        mTrackHold = hold;
        mTrackGrab = grab;
    }

    track_hold edit_session::track_held(u32 id) const noexcept {
        const bool active = id != 0 && mTrackItem == id && mContext != nullptr &&
          ImGui::GetCurrentContext() == mContext && mContext->ActiveId == id;
        return active ? mTrackHold : track_hold::NONE;
    }

    std::optional<math::vec2> edit_session::number_press(bool includeHeld) const noexcept {
        if (track_held(mHeldNumber) == track_hold::POINTER) {
            return std::nullopt;
        }
        return held_press(includeHeld);
    }

    std::optional<math::vec2> edit_session::held_press(bool includeHeld) const noexcept {
        if (mHeldNumber == 0 || ImGui::GetCurrentContext() != mContext || mHeldNumberFrame != mContext->FrameCount ||
          mContext->ActiveId != mHeldNumber) {
            return std::nullopt;
        }
        const ImGuiIO &io = mContext->IO;
        if (!io.MouseDown[ImGuiMouseButton_Left] || (!includeHeld && !io.MouseClicked[ImGuiMouseButton_Left])) {
            return std::nullopt;
        }
        const ImVec2 press = io.MouseClickedPos[ImGuiMouseButton_Left];
        return math::vec2(press.x, press.y);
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

    void edit_session::release_held_value() noexcept {
        if (mContext != nullptr && ImGui::GetCurrentContext() == mContext && mContext->ActiveId != 0 &&
          (mContext->ActiveId == mHeldNumber || mContext->ActiveId == mDragItem)) {
            ImGui::ClearActiveID();
        }
        mDragItem = 0;
        mHeldNumber = 0;
        end_drag();
    }

    bool edit_session::holds_value() const noexcept {
        if (held_press(true)) {
            return true;
        }
        return mDragItem != 0 && mContext != nullptr && ImGui::GetCurrentContext() == mContext &&
          mContext->ActiveId == mDragItem && mContext->ActiveIdIsAlive == mDragItem &&
          mContext->IO.MouseDown[ImGuiMouseButton_Left] && !ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    }

    void edit_session::report_drag(bool started) noexcept {
        follow_context();
        // A number field that went away during a drag can leave its owner behind.
        const bool surface = mContext->ActiveId != mDragOwner && mContext->ActiveIdSource == ImGuiInputSource_Mouse;
        mDragItem = surface ? mContext->ActiveId : 0;
        mDrags += started ? 1 : 0;
        mDragFrame = ImGui::GetFrameCount();
    }

    u64 edit_session::drag_of_frame() const noexcept {
        return mDragFrame == ImGui::GetFrameCount() ? mDrags : 0;
    }

    void edit_session::press_to_paste(u32 row) noexcept {
        mPasteRow = row;
        mPastePressed = ImGui::GetIO().MouseClickedTime[ImGuiMouseButton_Left];
    }

    u32 edit_session::paste_row() const noexcept {
        if (mPasteRow == 0 || ImGui::GetCurrentContext() == nullptr) {
            return 0;
        }
        const ImGuiIO &io = ImGui::GetIO();
        const bool held = io.MouseDown[ImGuiMouseButton_Left] || io.MouseReleased[ImGuiMouseButton_Left];
        // A later press has its own time, so nothing has to forget this one.
        return held && io.MouseClickedTime[ImGuiMouseButton_Left] == mPastePressed ? mPasteRow : 0;
    }

    void edit_session::discard_text() noexcept {
        if (mOwnerInScene) {
            if (mOwner != 0 && mContext != nullptr && ImGui::GetCurrentContext() == mContext &&
              mContext->ActiveId == mOwner) {
                ImGui::ClearActiveID();
            }
            clear_owner();
        }
        if (mPendingInScene) {
            clear_pending();
        }
    }

    void edit_session::clear_owner() noexcept {
        mOwner = 0;
        mOwnerInScene = false;
        mBuffer[0] = '\0';
        mInitialText.clear();
        mCut = false;
        mUnbounded = false;
    }

    void edit_session::clear_pending() noexcept {
        mPendingOwner = 0;
        mPendingInScene = false;
        mPendingText.clear();
        mPendingInitialText.clear();
        mPendingCut = false;
    }

    void edit_session::reset() noexcept {
        clear_owner();
        clear_pending();
        mEscapedUnchangedFrame = -1;
        mPasteRow = 0;
        mHeldNumber = 0;
        mDragItem = 0;
        mHeldNumberFrame = -1;
        mTrackItem = 0;
        mTrackHold = track_hold::NONE;
        mTrackGrab.reset();
        mDragFrame = -1;        // the count goes on: another drag never takes an earlier one's number
        end_drag();
    }

    void edit_session::finish(edit_result &result) {
        const bool changed = !mCut && mInitialText != mBuffer.data();
        result.committed = changed;
        result.cancelled = !changed;
        mOwner = 0;
        mOwnerInScene = false;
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

    bool edit_session::input(
      const rect &frame,
      u32 id,
      const char *hiddenLabel,
      i32 flags,
      const typography *drawer,
      type_role role,
      bool &drawn
    ) {
        // TempInputText's steps (imgui_widgets.cpp, 1.91.9b), with the callback it does not pass: on the first frame
        // the active id is cleared so InputTextEx takes it back, and the temporary input is marked as this id's.
        ImGuiContext &context = *ImGui::GetCurrentContext();
        const bool init = context.TempInputId != id;
        if (init) {
            ImGui::ClearActiveID();
        } else {
            // Keep the phase small before InputTextEx adds this frame's delta, for both stock and shaped text.
            // A negative value is the steady interval after typing or moving the caret.
            ImGuiInputTextState *state = ImGui::GetInputTextState(id);
            if (state != nullptr && state->CursorAnim >= CARET_PERIOD) {
                state->CursorAnim = std::fmod(state->CursorAnim, CARET_PERIOD);
            }
        }
        context.CurrentWindow->DC.CursorPos = ImVec2(frame.min.x, frame.min.y);
        context.LastItemData.ItemFlags |= ImGuiItemFlags_AllowDuplicateId;
        ImGuiInputTextFlags wanted = static_cast<ImGuiInputTextFlags>(flags) | ImGuiInputTextFlags_MergedItem;
        if (mUnbounded) {
            wanted |= ImGuiInputTextFlags_CallbackResize;
        }
        if (drawer != nullptr) {
            wanted |= ImGuiInputTextFlags_CallbackEdit;
        }
        edit_callback_data edit = {&mBuffer, drawer, role, drawn};
        const bool changed = ImGui::InputTextEx(
          hiddenLabel,
          nullptr,
          mBuffer.data(),
          static_cast<int>(mUnbounded ? mBuffer.size() : EDIT_BUFFER_SIZE),
          ImVec2(frame.width(), frame.height()),
          wanted,
          &edit_callback,
          &edit
        );
        drawn = edit.drawn;
        if (init) {
            CONJURE_ASSERT(context.ActiveId == id, "an edit's InputTextEx took the active id");
            context.TempInputId = context.ActiveId;
        }
        return changed;
    }

    void edit_session::context_shutdown(ImGuiContext *context, ImGuiContextHook *hook) {
        (void) context;
        edit_session *session = static_cast<edit_session *>(hook->UserData);
        session->mContext = nullptr;
        session->reset();
        session->mContextHook = 0;
    }
}
