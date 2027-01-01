#include "editor/ui/panels/model_tab.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/core/scene_view.h"
#include "editor/ui/scene_overlays.h"

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/kit.h"

#include "conjure/core/assert.h"
#include "conjure/engine/application.h"
#include "conjure/renderer/render_scene.h"

#include <algorithm>
#include <format>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        [[nodiscard]] std::string model_figures(const model_preview &stage) {
            const auto metres = stage.bounds.size();
            auto number = std::to_string(stage.triangles);
            for (usize end = number.size(); end > 3; end -= 3) {
                number.insert(end - 3, 1, ',');
            }
            return std::format("{:.4g} × {:.4g} × {:.4g} m  |  {} {}  |  {} {}",
              metres.x, metres.y, metres.z, number, stage.triangles == 1 ? "triangle" : "triangles",
              stage.materials, stage.materials == 1 ? "material" : "materials");
        }
    }

    void model_tab::fit() {
        mFit = true;
    }

    void model_tab::clear() {
        mStage.reset();
        mSource.reset();
        mWire.clear();
        mOutline.clear();
        mStats.clear();
        mReason = {};
        mReady = false;
        mFit = true;
        mDragging = false;
    }

    void model_tab::update(editor_context &context, assets::asset_id source) {
        mVisible = std::exchange(mDrawn, false);
        const auto *database = context.asset_database();
        if (source.is_null() || !database) {
            clear();
        } else if (mSource.is_bound() && mRevision != database->revision()) {
            // A tab can be covered during reimport or Undo. Drop its old world too.
            mRevision = database->revision();
            const auto file = database->find(source);
            if (!file || file->payloadHash != mHash || database->last_import(source).attempt != mAttempt) {
                clear();
            }
        }
    }

    void model_tab::refresh(
      editor_context &context, const assets::asset_record &file, u64 attempt, std::string_view collision
    ) {
        if (mSource.id() != file.id || mHash != file.payloadHash || mAttempt != attempt) {
            clear();
            mRevision = context.asset_database()->revision();
            mAttempt = attempt;
            mHash = file.payloadHash;
            if (file.status == assets::asset_record_status::IMPORT_FAILED || !mHash || !context.assets()) {
                mReason = "Could not open the imported model. See Properties.";
                return;
            }
            if (context.asset_database()->is_import_deferred(file.id)) {
                mReason = "Waiting for the model to import.";
                return;
            }
            mSource = context.assets()->load(file.id);
        }
        if (!mSource.is_terminal()) {
            return;
        }
        const auto *model = mSource.get<renderer::model_asset>();
        if (!model) {
            mReason = "Could not read this model. Reimport it in Assets.";
            return;
        }
        const bool newModel = mVersion != mSource.version();
        if (mStage && !newModel && mCollision == collision && !mStage->changed()) {
            return;
        }
        mVersion = mSource.version();
        mCollision = collision;
        mReady = false;
        mReason = {};
        mStage = std::make_shared<model_preview>(context);
        const auto path = context.asset_database()->asset_path_of(file.id);
        if (!path || !mStage->build(context, *model, *path, collision)) {
            mReason = "This model has no mesh to show.";
            mStats.clear();
            return;
        }
        mStats = model_figures(*mStage);
        mFit = mFit || newModel;
        mWire.clear();
        mOutline.clear();
        if (mWireframe) {
            mWireComplete = mStage->edges(false, mWire);
        }
        if (mShapes) {
            mOutlineComplete = mStage->edges(true, mOutline);
        }
        mDirty = true;
    }

    bool model_tab::submit(editor_context &context) {
        auto *instance = context.renderer();
        if (!mVisible || !mStage || !mReason.empty() || context.is_headless() || !instance ||
          !instance->imgui() || mSource.version() != mVersion || mStage->changed()) {
            return false;
        }
        if (!mStage->uploads_changed(*instance) && !mDirty) {
            return false;
        }
        auto view = make_editor_camera_view(mView.camera, {}, true);
        view.flags = renderer::view_flags::ISOLATED_SHADOWS | renderer::view_flags::KEEP_COVERAGE_ALPHA;
        mStage->ground(*instance, mGrid);
        if (!mPicture.render(instance, view)) {
            mDirty = true;
            return false;
        }
        context.engine().preview_world(std::shared_ptr<ecs::world>(mStage, &mStage->world));
        const math::vec2 pixels(mPicture.target_size());
        mShownClip = mView.camera.projection_matrix(pixels.x / pixels.y) * view.viewFromWorld;
        mReady = true;
        mDirty = false;
        return true;
    }

    void model_tab::controls(kit::rect canvas) {
        const auto mouse = kit::mouse_position();
        f32 wheel = 0;
        if (mouse && canvas.contains(*mouse) && kit::window_hovered()) {
            wheel = kit::mouse_wheel();
            if (kit::mouse_clicked(kit::mouse_button::LEFT) || kit::mouse_clicked(kit::mouse_button::MIDDLE)) {
                mDragging = true;
                mMiddle = kit::mouse_clicked(kit::mouse_button::MIDDLE);
                kit::focus_window();
            }
        }
        const auto button = mMiddle ? kit::mouse_button::MIDDLE : kit::mouse_button::LEFT;
        mDragging = mDragging && kit::mouse_down(button) && !kit::application_focus_lost();
        if (mDragging || wheel != 0) {
            kit::capture_input();
            const auto delta = mDragging && !kit::mouse_clicked(button) ? kit::mouse_delta() : math::vec2(0);
            mView.move(delta, mMiddle, canvas.height(), wheel);
            mDirty = mDirty || wheel != 0 || delta != math::vec2(0);
        }
    }

    void model_tab::toolbar(kit::rect area) {
        auto &kit = kit::require_kit();
        const f32 scale = kit.tokens().scale;
        const auto paint = kit::painter::window();
        paint.fill(area, kit::colour_token::HEAD);
        const kit::clip_scope cut(paint, area);
        const auto place = [&](f32 x, f32 width) {
            return kit::rect::at({area.min.x + x * scale, area.min.y + 4 * scale}, {width * scale, 24 * scale});
        };
        const auto emphasis = mView.fitting || mFit ? kit::tone::ACCENT : kit::tone::NONE;
        if (kit::button("model_fit", {.label = "Fit", .emphasis = emphasis, .height = kit::control_height::SMALL},
          place(8, 40))) {
            fit();
        }
        (void) kit::tooltip("Fit the model (F)");
        const f32 right = area.width() / scale - 8;
        if (right < 140) {
            return;
        }
        const auto choice = [&](std::string_view key, std::string_view name, std::string_view svg, f32 x,
                                bool &value, bool enabled) {
            if (!kit.icons().contains(key)) {
                const auto added = kit.icons().add(key, svg);
                CONJURE_ASSERT(added.has_value(), "the model toolbar icon must be valid");
                (void) added;
            }
            const kit::disabled_scope dim(!enabled);
            const bool pressed = kit::toggle(key, {.icon = key, .label = name, .on = value && enabled}, place(x, 24));
            (void) kit::tooltip(enabled ? name : "Import collision in Properties to see its outline.");
            if (pressed && enabled) {
                value = !value;
                mDirty = true;
                return true;
            }
            return false;
        };
        choice("model.grid", "Show grid",
          R"(<svg viewBox="0 0 16 16" stroke="currentColor" fill="none"><path )"
          R"(d="M2 5H14M2 11H14M5 2V14M11 2V14"/></svg>)", right - 84, mGrid, true);
        if (choice("model.collision", "Show collision",
          R"(<svg viewBox="0 0 16 16" stroke="currentColor" fill="none"><path d="M1 14H15M5 3L8 11L12 4"/>)"
          R"(<circle cx="5" cy="3" r="2"/></svg>)", right - 54, mShapes, mStage && mStage->has_collision())) {
            mOutline.clear();
            if (mShapes && mStage) {
                mOutlineComplete = mStage->edges(true, mOutline);
            }
        }
        if (choice("model.wireframe", "Show wireframe",
          R"(<svg viewBox="0 0 16 16" stroke="currentColor" fill="none"><path )"
          R"(d="M2 4L8 1L14 4V12L8 15L2 12ZM2 4L8 7L14 4M8 7V15M2 12L8 9L14 12M8 9V1"/></svg>)",
          right - 24, mWireframe, true)) {
            mWire.clear();
            if (mWireframe && mStage) {
                mWireComplete = mStage->edges(false, mWire);
            }
        }
    }

    kit::rect model_tab::draw(
      editor_context &context, kit::rect body, const assets::asset_record &file, u64 attempt, std::string_view collision
    ) {
        auto &kit = kit::require_kit();
        const auto &tokens = kit.tokens();
        const f32 scale = tokens.scale;
        const f32 top = std::min(body.max.y, body.min.y + 32 * scale);
        const f32 split = body.max.x - std::min(body.width() * 0.5f, 290 * scale);
        const kit::rect sidebar = {{split, top}, body.max};
        const kit::rect canvas = {{body.min.x, top}, {split, body.max.y}};
        if (canvas.empty()) {
            return sidebar;
        }
        const kit::layout_guard guard;
        mDrawn = true;
        refresh(context, file, attempt, collision);
        const auto pixels = mPicture.pixel_size();
        mPicture.set_rectangle(canvas.min, canvas.max - canvas.min);
        const bool resized = pixels != mPicture.pixel_size();
        const auto colour = tokens.colour(kit::colour_token::SUNKEN);
        const auto &backdrop = tokens.fill(kit::fill_token::VIEWPORT);
        mDirty = mDirty || resized || mTheme != colour || mBackdrop != backdrop;
        mTheme = colour;
        mBackdrop = backdrop;

        toolbar({body.min, {body.max.x, top}});
        if (mStage && mReason.empty()) {
            if (mFit || (resized && mView.fitting)) {
                mView.fit(mStage->bounds, canvas.width() / canvas.height(), mStage->instances);
                mDirty = true;
                mFit = false;
            }
            controls(canvas);
        }
        kit::widget_scope scope("model_canvas", canvas,
          {.focusable = false, .buttons = kit::mouse_button_flags::ALL});
        const auto &paint = scope.paint();
        const kit::clip_scope clip(paint, canvas);
        paint.fill(canvas, kit::fill_token::VIEWPORT);
        const u64 handle = mReady ? mPicture.shown_texture() : 0;
        if (handle && mReason.empty()) {
            paint.image(handle, canvas);
            const auto overlay = [&](const std::vector<model_line> &lines, kit::colour_token ink, f32 width) {
                for (const auto &line : lines) {
                    if (auto edge = clip_segment(mShownClip, line.a, line.b, canvas)) {
                        paint.line(edge->from, edge->to, ink, width * scale);
                    }
                }
            };
            overlay(mWire, kit::colour_token::STRONG, 1.0f);
            overlay(mOutline, kit::colour_token::ONLINE, 1.5f);
        } else {
            std::string_view message = "Opening model…";
            if (context.is_headless() || !context.renderer() || !context.renderer()->imgui()) {
                message = "No renderer is available to draw this model.";
            }
            paint.text_in(kit::type_role::BODY, canvas, kit::colour_token::MUTED,
              mReason.empty() ? message : mReason, kit::text_align::CENTRE);
        }
        if (!mStats.empty()) {
            const f32 width = kit.metrics().measure(kit::type_role::MONO_SMALL, mStats).x + 16 * scale;
            const auto badge = kit::rect::at({canvas.min.x + 10 * scale, canvas.max.y - 34 * scale},
              {width, 24 * scale});
            paint.fill(badge, kit::colour_token::OVERLAY, 4 * scale);
            paint.text_in(kit::type_role::MONO_SMALL, badge, kit::colour_token::STRONG, mStats,
              kit::text_align::CENTRE);
            if ((mWireframe && !mWireComplete) || (mShapes && !mOutlineComplete)) {
                const auto notice = kit::rect::at({badge.min.x, badge.min.y - 28 * scale}, {196 * scale, 24 * scale});
                paint.fill(notice, kit::colour_token::OVERLAY, 4 * scale);
                paint.text_in(kit::type_role::BODY, notice, kit::colour_token::WARNING,
                  "Only some edges are shown", kit::text_align::CENTRE);
            }
        }
        return sidebar;
    }
}

#endif
