#pragma once

#include <functional>
#include <utility>

#include <vine/graphics/Tool.hpp>
#include <vine/windowing/InputEvent.hpp>

namespace brepstudio
{

/**
 * @brief BrepStudio view's click/key tool: turns a completed click or product key chord into its owner's handler.
 *
 * @details
 * - A left-button click is `Claim::OnRelease`: pressing only arms the gesture and a drag past the router's slop
 *   becomes navigation instead. Picking reads only `ToolContext::picker()`; the tool keeps no camera or scene copy.
 * - Press changes nothing, so a cancelled gesture has nothing to undo.
 */
class BrepPickTool final : public vn::graphics::Tool {
  public:
    /// A click callback receiving the live tool context and click event.
    using Click = std::function<void(const vn::graphics::ToolContext& context, const vn::windowing::MouseEvent& event)>;

    /// A key callback receiving a key event while active; returns whether it consumed the key.
    using Key = std::function<bool(const vn::windowing::KeyEvent& event)>;

    /**
     * @brief Constructs the click/key tool.
     *
     * @param on_click Click callback; the view turns the live hit into selection.
     * @param on_key   Key callback for product chords; may be empty.
     */
    explicit BrepPickTool(Click on_click, Key on_key = {})
      : on_click_(std::move(on_click))
      , on_key_(std::move(on_key))
    {}

  public:
    void onActivate(vn::graphics::ToolContext& context) override
    {
        context_ = &context;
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
        (void)event;
    }

    void onRelease(const vn::windowing::MouseEvent& event) override
    {
        if (context_ != nullptr && on_click_) {
            on_click_(*context_, event);
        }
    }

    bool onKey(const vn::windowing::KeyEvent& event) override
    {
        return on_key_ && on_key_(event);
    }

    void onCancel(CancelReason reason) override
    {
        (void)reason;
    }

  private:
    Click                     on_click_;
    Key                       on_key_;
    vn::graphics::ToolContext* context_ = nullptr;
};

} // namespace brepstudio
