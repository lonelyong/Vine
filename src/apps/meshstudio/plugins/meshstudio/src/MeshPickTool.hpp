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
 * @brief The view's click/key tool: turns a completed click, product chord or one-shot box gesture back to the view.
 *
 * @details
 * - A click is `Claim::OnRelease`: pressing only arms the gesture, and releasing inside the click slop completes it;
 *   once the pointer travels past the slop the router hands the gesture to navigation, and this tool receives
 *   `onCancel(Abandoned)`. "Orbit the camera" and "pick something" are thus two router rules instead of a distance
 *   check in this class (`InputRouter::kClickSlopPixels` is the one shared slop).
 * - A box gesture is one-shot: `armRegionSelection()` arms the next left press, which claims `Claim::OnPress`, records
 *   the press point and target domain, and previews one rectangle while the pointer moves. Release beyond the slop
 *   commits the same preview value through the commit callback; release inside the slop runs ordinary click
 *   selection. Every terminal/cancel clears the preview and disarms, and press changes no selection.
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

    /// Supplies the view's active selection domain, captured when an armed press starts.
    using Domain = std::function<SelectionDomain()>;

    /// Receives the current preview value, or an empty value when the preview is hidden.
    using Preview = std::function<void(const std::optional<MeshBoxPreview>& preview)>;

    /// Receives the live context, the normalized request and the mode at the gesture's release.
    using Commit = std::function<void(const vn::graphics::ToolContext& context, const MeshRegionRequest& request,
                                      SelectionMode mode)>;

    /// Receives every armed-state transition.
    using ArmedChanged = std::function<void(bool armed)>;

    /// All callbacks one tool instance is wired to; `on_click` is the only required one for click selection.
    struct Callbacks {
        Click        on_click;
        Key          on_key;
        Domain       domain;
        Preview      on_preview;
        Commit       on_commit;
        ArmedChanged armed_changed;
    };

    /**
     * @brief Constructs the click tool with optional box-selection callbacks.
     *
     * @param on_click Click callback; the view turns the live pick hit into selection.
     * @param on_key   Key callback; the view owns its product chords. May be empty.
     */
    explicit MeshPickTool(Click on_click, Key on_key = {})
      : MeshPickTool(Callbacks{ std::move(on_click), std::move(on_key), {}, {}, {}, {} })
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
      , on_preview_(std::move(callbacks.on_preview))
      , on_commit_(std::move(callbacks.on_commit))
      , on_armed_changed_(std::move(callbacks.armed_changed))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context; // Live for the activation (`N7`); this class borrows it and keeps none of its values.
    }

    void onDeactivate() override
    {
        // The router cancels a running gesture before deactivation; an idle armed state still reports its transition
        // so a host that replaces or removes the tool never leaves a stale armed hint.
        clearState(true);
        context_ = nullptr;
    }

    Claim onPress(const vn::windowing::MouseEvent& event) override
    {
        if (event.button != vn::windowing::MouseButton::Left) {
            return Claim::None;
        }
        if (gesture_active_) {
            return Claim::None;
        }
        if (!armed_) {
            return Claim::OnRelease;
        }
        press_          = vn::math::Vec2d(event.x, event.y);
        current_        = press_;
        modifiers_      = event.modifiers;
        target_domain_  = on_domain_ ? on_domain_() : SelectionDomain::Node;
        gesture_active_ = true;
        preview_.reset();
        return Claim::OnPress;
    }

    void onMove(const vn::windowing::MouseEvent& event) override
    {
        if (!gesture_active_) {
            return; // No hover feedback; movement while unarmed belongs to navigation and is not observed here.
        }
        current_   = vn::math::Vec2d(event.x, event.y);
        modifiers_ = event.modifiers;
        updatePreview();
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        if (gesture_active_) {
            current_   = vn::math::Vec2d(event.x, event.y);
            modifiers_ = event.modifiers;
            const bool            drag          = beyondSlop(current_.x, current_.y);
            const MeshBoxPreview  preview       = resolveBoxPreview(press_, current_, modifiers_);
            const SelectionDomain target_domain = target_domain_;
            gesture_active_                     = false;
            setPreview(std::nullopt);
            setArmed(false);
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
        if (gesture_active_) {
            if (event.code == vn::windowing::KeyCode::Escape) {
                return false; // The router ends a captured gesture through onCancel(Escape).
            }
            modifiers_ = event.modifiers;
            updatePreview();
            return true;
        }
        if (armed_ && event.pressed && event.code == vn::windowing::KeyCode::Escape) {
            cancelRegionSelection();
            return true; // Disarm before the view's Escape-clears-selection rule can run.
        }
        return on_key_ && on_key_(event);
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason; // Every cancel drops the gesture without changing selection.
        clearState(true);
    }

  public:
    /// Arms the next left press as a box gesture; idempotent while armed and ignored while a gesture is running.
    void armRegionSelection()
    {
        if (gesture_active_ || armed_) {
            return;
        }
        setArmed(true);
    }

    /// Drops any running gesture, preview and armed state without changing selection.
    void cancelRegionSelection()
    {
        clearState(true);
    }

    /// @return Whether the next left press is armed to start a box gesture.
    bool isRegionSelectionArmed() const noexcept
    {
        return armed_;
    }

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

    /// Updates the armed bit and announces a change.
    void setArmed(const bool armed)
    {
        if (armed_ == armed) {
            return;
        }
        armed_ = armed;
        if (on_armed_changed_) {
            on_armed_changed_(armed_);
        }
    }

    /// Clears gesture/preview/armed state; @p announce reports preview and armed transitions to the owner.
    void clearState(const bool announce)
    {
        gesture_active_ = false;
        if (announce) {
            setPreview(std::nullopt);
            setArmed(false);
            return;
        }
        preview_.reset();
        armed_ = false;
    }

  private:
    Click        on_click_;
    Key          on_key_;
    Domain       on_domain_;
    Preview      on_preview_;
    Commit       on_commit_;
    ArmedChanged on_armed_changed_;
    /// Live view query; valid only while activated (`N7`).
    vn::graphics::ToolContext* context_ = nullptr;
    bool                       armed_{ false };
    bool                       gesture_active_{ false };
    vn::math::Vec2d            press_{};
    vn::math::Vec2d            current_{};
    vn::windowing::ModifierKey modifiers_{ vn::windowing::ModifierKey::None };
    SelectionDomain            target_domain_{ SelectionDomain::Node };
    std::optional<MeshBoxPreview> preview_;
};

} // namespace meshstudio
