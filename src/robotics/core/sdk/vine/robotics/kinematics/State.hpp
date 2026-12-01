#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <cstddef>
#include <unordered_map>

#include <vine/raw_ptr.hpp>

#include "QState.hpp"

VN_ROBOTICS_KINEMATICS_NS_BEGIN

/**
 * @brief Scene state: the joint-space state of every frame tree in a scene.
 *
 * The scene itself is stateless; a State is passed in from outside and carries one QState per frame tree,
 * keyed by the tree's root frame. A frame answers through the state of the tree it belongs to, whichever frame
 * in that tree is used as the lookup key, so a workcell state set up on the world frame serves every device in it.
 */
class State {
  public:
    /**
     * @brief Constructs an empty scene state.
     */
    State() = default;

  public:
    /**
     * @brief Registers the joints of one frame tree, replacing that tree's state.
     *
     * The state is stored under the tree's root frame. Pass the tree root (a workcell's world frame, or a standalone
     * device's base frame); a middle frame registers only its own subtree.
     *
     * @param root_frame The frame whose subtree is registered; a null frame registers an empty state.
     */
    void setup(const Frame* root_frame)
    {
        states_[rootOf(root_frame)].setup(root_frame);
    }

    /**
     * @brief Returns the state of the frame tree the frame belongs to, creating it when absent.
     *
     * @param frame Any frame of the tree.
     * @return The tree's QState.
     */
    QState& qstate(const Frame* frame)
    {
        return states_[rootOf(frame)];
    }

    /**
     * @brief Returns the state of the frame tree the frame belongs to.
     *
     * @param frame Any frame of the tree.
     * @return The tree's QState, or an empty state when that tree has not been set up.
     */
    const QState& qstate(const Frame* frame) const
    {
        const auto it = states_.find(rootOf(frame));
        if (it != states_.end()) {
            return it->second;
        }
        static const QState kEmpty;
        return kEmpty;
    }

    /**
     * @brief Copies the values of the joints shared with another state.
     *
     * @param other The source state.
     */
    void copyFrom(const State& other)
    {
        for (const auto& [root, state] : other.states_) {
            states_[root].copyFrom(state);
        }
    }

  private:
    /**
     * @brief Returns the root frame of the tree the frame belongs to.
     *
     * @param frame The frame to walk up from; null stays null.
     * @return The root frame.
     */
    static const Frame* rootOf(const Frame* frame)
    {
        const Frame* root = frame;
        while (root != nullptr && root->parent() != nullptr) {
            root = root->parent();
        }
        return root;
    }

  private:
    std::unordered_map<const Frame*, QState> states_;
};

VN_ROBOTICS_KINEMATICS_NS_END
