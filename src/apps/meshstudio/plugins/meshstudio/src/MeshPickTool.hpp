#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

#include <vine/math/Rect2.hpp>
#include <vine/math/Vector2.hpp>

#include <vine/appfw/Selection.hpp>
#include <vine/graphics/InputRouter.hpp>
#include <vine/graphics/Tool.hpp>
#include <vine/windowing/InputEvent.hpp>

#include "MeshRegionTypes.hpp"
#include "MeshSelectionTool.hpp"

namespace meshstudio
{

/**
 * @brief Resolves the box gesture's preview and commit value from its press, current pointer and modifiers.
 *
 * @details
 * - The rectangle is normalized once here in logical event pixels; a rightward drag (`current.x > press.x`) is
 *   `Enclosed`, everything else (including a vertical drag) is `Crossing`.
 * - Modifiers map only through `appfw::selectionModeFor()`; the target selection domain is not part of the value.
 *
 * @param press     Press point in logical event pixels.
 * @param current   Current or release point in the same unit.
 * @param modifiers Current modifier flags.
 * @return The preview value the overlay draws and release commits.
 */
inline MeshBoxPreview resolveBoxPreview(const vn::math::Vec2d& press, const vn::math::Vec2d& current,
                                        const vn::windowing::ModifierKey modifiers) noexcept
{
    MeshBoxPreview preview;
    preview.rect = vn::math::Rect2d(std::min(press.x, current.x), std::min(press.y, current.y),
                                    std::max(press.x, current.x), std::max(press.y, current.y));
    preview.rule = current.x > press.x ? MeshRegionRule::Enclosed : MeshRegionRule::Crossing;
    preview.mode = vn::appfw::selectionModeFor(modifiers);
    return preview;
}

/**
 * @brief The view's click/key tool: turns a completed click, product chord or box gesture back to the view.
 *
 * @details
 * - A click is `Claim::OnRelease`: pressing only arms the gesture, and releasing inside the click slop completes it;
 *   once the pointer travels past the slop the router hands the gesture to navigation, and this tool receives
 *   `onCancel(Abandoned)`. "Orbit the camera" and "pick something" are thus two router rules instead of a distance
 *   check in this class (`InputRouter::kClickSlopPixels` is the one shared slop).
 * - KEYS BELONG TO THE RUNNING PRESS FIRST: while a click press is armed (`Claim::OnRelease`, which the router
 *   holds as a running gesture until the release) or a box gesture is captured, this tool leaves Escape to the
 *   router (which ends the press through `onCancel(Escape)`) and consumes every other key, so view chords (digits,
 *   `Ctrl+A` / `Ctrl+I`) cannot mutate the selection underneath a press that is about to commit.
 * - THE VIEW'S PERSISTENT SELECTION TOOL (`SelectionTool`) decides every left press: the active tool is read through
 *   the owner's callback when the press arrives. `Click` claims `OnRelease` (the click rule above); `Box` claims
 *   `OnPress`, records the press point and target domain, and previews one rectangle while the pointer moves.
 *   Release beyond the slop commits the same preview value through the commit callback; release inside the slop runs
 *   ordinary click selection. The tool stays active after the gesture; only a cancel clears a running gesture, and
 *   it leaves the tool unchanged.
 * - `Box` declines a press that carries Alt (`Claim::None`): the camera manipulator receives the left press and
 *   orbits, so navigation stays reachable while the tool owns the bare left button.
 * - Picking uses only `ToolContext::picker()`: viewport size, camera, scene and presented picture come from the view,
 *   and this class keeps no copy of any of them (`graphics-interaction.md` `N4`).
 * - Left button only: other buttons answer `Claim::None` and remain available to the window and navigation.
 * - Press changes nothing (`P2`): the gesture may still become a navigation drag and then it was never a click.
 */
class MeshPickTool final : public vn::graphics::Tool {
  public:
    /// Dedicated layer bit of selection highlight overlays: the pick mask excludes it so a highlight cannot steal a hit.
    static constexpr std::uint32_t kOverlayLayer = 1u << 31;

    /// A click callback receiving the live tool context and the click's modifiers.
    using Click = std::function<void(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)>;

    /// A key callback receiving a key event while this view is active; returns whether it consumed the key.
    using Key = std::function<bool(const vn::windowing::KeyEvent& event)>;

    /// Supplies the view's active selection domain, captured when a box press starts.
    using Domain = std::function<SelectionDomain()>;

    /// Supplies the view's active selection tool, read when a left press is decided.
    using ActiveTool = std::function<SelectionTool()>;

    /// Receives the current preview value, or an empty value when the preview is hidden.
    using Preview = std::function<void(const std::optional<MeshBoxPreview>& preview)>;

    /// Receives the live context, the normalized request and the mode at the gesture's release.
    using Commit = std::function<void(const vn::graphics::ToolContext& context, const MeshRegionRequest& request,
                                      SelectionMode mode)>;

    /// All callbacks one tool instance is wired to; `on_click` is the only required one for click selection.
    struct Callbacks {
        Click      on_click;
        Key        on_key;
        Domain     domain;
        ActiveTool active_tool;
        Preview    on_preview;
        Commit     on_commit;
    };

    /**
     * @brief Constructs the click tool with optional box-selection callbacks.
     *
     * @param on_click Click callback; the view turns the live pick hit into selection.
     * @param on_key   Key callback; the view owns its product chords. May be empty.
     */
    explicit MeshPickTool(Click on_click, Key on_key = {})
      : MeshPickTool(Callbacks{ .on_click = std::move(on_click), .on_key = std::move(on_key) })
    {}

    /**
     * @brief Constructs the tool from its complete callback set.
     *
     * @param callbacks Callbacks wired to the owning view; missing optional callbacks disable that half.
     */
    explicit MeshPickTool(Callbacks callbacks)
      : on_click_(std::move(callbacks.on_click))
      , on_key_(std::move(callbacks.on_key))
      , on_domain_(std::move(callbacks.domain))
      , on_active_tool_(std::move(callbacks.active_tool))
      , on_preview_(std::move(callbacks.on_preview))
      , on_commit_(std::move(callbacks.on_commit))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context; // Live for the activation (`N7`); this class borrows it and keeps none of its values.
    }

    void onDeactivate() override
    {
        // The router cancels a running gesture before deactivation; drop the preview so a host that replaces or
        // removes the tool never leaves a stale rectangle behind.
        clearState();
        context_ = nullptr;
    }

    Claim onPress(const vn::windowing::MouseEvent& event) override
    {
        if (event.button != vn::windowing::MouseButton::Left || gesture_active_ || click_armed_) {
            return Claim::None;
        }
        if (on_active_tool_ == nullptr || on_active_tool_() != SelectionTool::Box) {
            click_armed_ = true;
            return Claim::OnRelease;
        }
        // ALT LEAVES THE LEFT BUTTON TO NAVIGATION: the box tool owns left-drag, so an Alt press is declined and the
        // camera manipulator's left-drag orbit stays reachable without leaving the tool.
        if (vn::testFlag(event.modifiers, vn::windowing::ModifierKey::Alt)) {
            return Claim::None;
        }
        press_          = vn::math::Vec2d(event.x, event.y);
        current_        = press_;
        modifiers_      = event.modifiers;
        target_domain_  = on_domain_ ? on_domain_() : SelectionDomain::Node;
        gesture_active_ = true;
        setPreview(std::nullopt);
        return Claim::OnPress;
    }

    void onMove(const vn::windowing::MouseEvent& event) override
    {
        if (!gesture_active_) {
            return; // No hover feedback; movement the tool did not capture belongs to navigation.
        }
        current_   = vn::math::Vec2d(event.x, event.y);
        modifiers_ = event.modifiers;
        updatePreview();
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        click_armed_ = false;
        if (gesture_active_) {
            current_   = vn::math::Vec2d(event.x, event.y);
            modifiers_ = event.modifiers;
            const bool            drag          = beyondSlop(current_.x, current_.y);
            const MeshBoxPreview  preview       = resolveBoxPreview(press_, current_, modifiers_);
            const SelectionDomain target_domain = target_domain_;
            gesture_active_                     = false;
            setPreview(std::nullopt);
            if (drag) {
                if (context_ != nullptr && on_commit_) {
                    MeshRegionRequest request;
                    request.rect   = preview.rect;
                    request.rule   = preview.rule;
                    request.domain = target_domain;
                    on_commit_(*context_, request, preview.mode);
                }
                return;
            }
        }
        if (context_ != nullptr && on_click_) {
            on_click_(*context_, event);
        }
    }

    bool onKey(const vn::windowing::KeyEvent& event) override
    {
        // AN ARMED CLICK PRESS IS A RUNNING GESTURE TOO (the router holds it as GesturePending): Escape is the
        // router's cancel and every other key is consumed, so a view chord cannot change the selection between the
        // press and the release that commits it.
        if (gesture_active_ || click_armed_) {
            if (event.code == vn::windowing::KeyCode::Escape) {
                return false; // The router ends the running gesture through onCancel(Escape).
            }
            if (gesture_active_) {
                modifiers_ = event.modifiers;
                updatePreview();
            }
            return true;
        }
        return on_key_ && on_key_(event);
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason; // Every cancel drops the gesture without changing selection.
        clearState();
    }

  public:
    /// @return Whether a box gesture currently has the captured pointer.
    bool isRegionGestureActive() const noexcept
    {
        return gesture_active_;
    }

  private:
    /// @return Whether (@p x, @p y) lies beyond the router's click slop from the gesture's press point.
    bool beyondSlop(const double x, const double y) const noexcept
    {
        return std::abs(x - press_.x) + std::abs(y - press_.y) > vn::graphics::InputRouter::kClickSlopPixels;
    }

    /// Recomputes the preview from the current point/modifiers and forwards a changed value.
    void updatePreview()
    {
        if (!gesture_active_ || !beyondSlop(current_.x, current_.y)) {
            setPreview(std::nullopt);
            return;
        }
        setPreview(resolveBoxPreview(press_, current_, modifiers_));
    }

    /**
     * @brief Stores and announces one preview value, skipping equal values.
     *
     * @param preview New preview, or empty to hide the overlay.
     */
    void setPreview(const std::optional<MeshBoxPreview>& preview)
    {
        if (preview_ == preview) {
            return;
        }
        preview_ = preview;
        if (on_preview_) {
            on_preview_(preview_);
        }
    }

    /// Clears the gesture, the armed click press and its preview, announcing the preview's disappearance.
    void clearState()
    {
        gesture_active_ = false;
        click_armed_    = false;
        setPreview(std::nullopt);
    }

  private:
    Click      on_click_;
    Key        on_key_;
    Domain     on_domain_;
    ActiveTool on_active_tool_;
    Preview    on_preview_;
    Commit     on_commit_;
    /// Live view query; valid only while activated (`N7`).
    vn::graphics::ToolContext* context_ = nullptr;
    /// A box gesture holds the pointer and previews a rectangle.
    bool                       gesture_active_{ false };
    /// A click press claimed with `Claim::OnRelease` is armed until its release or cancel.
    bool                       click_armed_{ false };
    vn::math::Vec2d            press_{};
    vn::math::Vec2d            current_{};
    vn::windowing::ModifierKey modifiers_{ vn::windowing::ModifierKey::None };
    SelectionDomain            target_domain_{ SelectionDomain::Node };
    std::optional<MeshBoxPreview> preview_;
};

} // namespace meshstudio
