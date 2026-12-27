#pragma once

#include <cstdint>
#include <functional>
#include <utility>

#include <vine/graphics/Tool.hpp>
#include <vine/windowing/InputEvent.hpp>

namespace meshstudio
{

/**
 * @brief The view's click/key tool: turns a completed click or product chord back into this view's interaction handler.
 *
 * @details
 * - A click is `Claim::OnRelease`: pressing only arms the gesture, and releasing inside the click slop completes it;
 *   once the pointer travels past the slop the router hands the gesture to navigation, and this tool receives
 *   `onCancel(Abandoned)`. "Orbit the camera" and "pick something" are thus two router rules instead of a distance
 *   check in this class (`InputRouter::kClickSlopPixels` is the one shared slop).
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

    /**
     * @brief Constructs the click tool.
     *
     * @param on_click Click callback; the view turns the live pick hit into selection.
     * @param on_key   Key callback; the view owns its product chords (selection-domain digits). May be empty.
     */
    explicit MeshPickTool(Click on_click, Key on_key = {})
      : on_click_(std::move(on_click))
      , on_key_(std::move(on_key))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context; // Live for the activation (`N7`); this class borrows it and keeps none of its values.
    }

    void onDeactivate() override
    {
        context_ = nullptr;
    }

    Claim onPress(const vn::windowing::MouseEvent& event) override
    {
        return event.button == vn::windowing::MouseButton::Left ? Claim::OnRelease : Claim::None;
    }

    void onMove(const vn::windowing::MouseEvent& event) override
    {
        (void)event; // No hover feedback; movement while armed belongs to navigation and is not observed here.
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        if (context_ == nullptr || !on_click_) {
            return;
        }
        on_click_(*context_, event);
    }

    bool onKey(const vn::windowing::KeyEvent& event) override
    {
        return on_key_ && on_key_(event);
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason; // Press changes nothing, so a cancelled gesture has nothing to undo.
    }

  private:
    Click                     on_click_;
    Key                       on_key_;
    /// Live view query; valid only while activated (`N7`).
    vn::graphics::ToolContext* context_ = nullptr;
};

} // namespace meshstudio
