#pragma once

#include "editor/core/starter_content.h"
#include "editor/ui/project_flow.h"

#include "conjure/editor/kit/layout.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The form a new project is described in (#469): its name, the folder it goes into and the template it starts from.
// The start screen's New Project tab and File > New Project show this one form, so both ask the same and start with the
// same answers. It is drawn with the widget kit alone; whoever shows it adds the button that creates the project and
// says what went wrong. Private to the editor's UI. Main thread.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    // The editable part of a pack excludes the unavailable and the required rows. Both still count in the total.
    struct starter_pack {
        std::span<const starter::item> items = {};
        usize checked = 0;
        bool canAdd = false;
        bool canRemove = false;

        starter_pack(
          std::span<const starter::item> group,
          const starter::choices &picked,
          const starter::sources &needs
        );
        void toggle(starter::choices &picked, const starter::sources &needs) const;
    };

    class new_project_form final {
        public:
            /// <summary>
            /// The kit keys of the form's fields and of its templates' rows, in the id scope the form is drawn in.
            /// </summary>
            static constexpr std::string_view NAME_KEY = "name";
            static constexpr std::string_view LOCATION_KEY = "folder";
            static constexpr std::string_view SIMPLE_KEY = "template_simple";
            static constexpr std::string_view EMPTY_KEY = "template_empty";

            /// <summary>
            /// The name a new project starts with.
            /// </summary>
            static constexpr std::string_view FIRST_NAME = "My Game";

        private:
            std::string mName = std::string(FIRST_NAME);
            std::string mLocation = "";
            starter::catalogue mCatalogue = {};
            starter::choices mPicked = {};
            starter::choices mOpen = {};
            std::string mProblem = {};
            bool mResetScroll = true;
            project_flow::project_template mTemplate = project_flow::project_template::SIMPLE;

        public:
            /// <summary>
            /// Starts the form again: FIRST_NAME, project_flow::default_location() as the system writes it, and
            /// Simple, or Empty in a build that cannot make Simple's objects.
            /// </summary>
            void reset(const editor_context &context);

            /// <summary>
            /// Draws the form 'width' pixels wide with its top-left corner at 'position'; the layout goes on below it.
            /// 'takeFocus' starts the name's edit in this frame. The name is read as it is typed, and the folder it
            /// adds to the location appears in the full project path below. True in the frame Enter ended the
            /// location edit. Needs a current kit context, inside an ImGui window.
            /// </summary>
            bool draw(const math::vec2 &position, f32 width, bool takeFocus);

            [[nodiscard]] const std::string &name() const noexcept {
                return mName;
            }

            /// <summary>
            /// The folder the project's own folder is made in, as it stands in the field.
            /// </summary>
            [[nodiscard]] const std::string &location() const noexcept {
                return mLocation;
            }

            /// <summary>
            /// What the project's own folder adds to the location ("\\My Game" on Windows), which the field shows
            /// after it: "" without a name or a location.
            /// </summary>
            [[nodiscard]] std::string own_folder() const;

            [[nodiscard]] project_flow::project_template chosen_template() const noexcept {
                return mTemplate;
            }

            /// <summary>
            /// A copy for the pending Create request. The command resolves dependencies afresh.
            /// </summary>
            [[nodiscard]] std::vector<std::string> starter_items() const {
                return {mPicked.begin(), mPicked.end()};
            }

        private:
            void draw_packs(const kit::rect &area);
            void draw_template(project_flow::project_template option, const kit::rect &area);
    };
}
