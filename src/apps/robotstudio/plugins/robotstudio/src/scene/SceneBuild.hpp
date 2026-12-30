#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/State.hpp>

#include "SceneSource.hpp"

namespace robotstudio
{

/// The leaf table's answer for "this geometry is not inside a link" (a rigid object has no links).
inline constexpr std::uint32_t kNoLink = 0xFFFFFFFFu;

/**
 * @brief What one `SceneSource` converted into: a node tree and the two address tables a view needs.
 *
 * @details
 * - `root` is a tree the caller attaches to whatever scene it chooses (or none); nothing here owns a `Scene`, a
 *   camera or a light, which are the view's.
 * - THE NAME MIRRORS `vn::graphics::SceneBuild`: `sceneFromModel(model)` and `sceneFromSource(source)` answer the same
 *   concept at their own layer - the built facts a view attaches - so the product's type says `SceneBuild` too (`G6`).
 *   It is a VALUE, not the walk: the walk is `sceneFromSource()`.
 * - `object_nodes[i]` is the node built for `SceneSource::objects[i]`, and null when that object draws nothing. It is
 *   the answer to "where does object i live in the picture", which is what a selection highlights and a camera frames.
 * - `leaves` maps every geometry leaf back to the object it was built for, and to the link and visual indices inside
 *   that object (a ray hit reports a geometry, not an index). A rigid object's leaves carry `kNoLink`.
 * - Every pointer in both tables is valid while `root` is alive: a rebuild drops all of them, which is the whole
 *   reason the view re-derives its maps after each content change (`N1`).
 * - `skipped_shapes` counts visuals the graphics layer could not turn into vertex data (a B-rep, a point cloud). One
 *   odd visual cannot cost the rest of the scene.
 */
struct SceneBuild {
    /// One leaf's address inside the document, as the tables report it.
    struct LeafEntry {
        /// Index into `SceneSource::objects`.
        std::uint32_t object{ 0 };
        /// Index into `Device::links()`, or `kNoLink` for a rigid object.
        std::uint32_t link{ kNoLink };
        /// Index into the owning body's visuals.
        std::uint32_t visual{ 0 };
    };

    /**
     * @brief One drawn geometry leaf: the geometry borrowed from the node tree and the document address it came from.
     *
     * @details
     * - The geometry is owned by `root`; the leaf borrows it so the view can swap its material for the highlight and
     *   give it ITS OWN material back while the build lives; the address answers which object or link owns it.
     */
    struct Leaf {
        vn::graphics::Geometry* geometry{ nullptr };
        LeafEntry               address;
    };

    /// One node whose pose the document's state answers, with the two frames the pose is asked between.
    struct PosableEntry {
        /// The transform node to pose; owned by `root`, so it lives exactly as long as the tree does.
        vn::rptr<vn::graphics::PositionAttitudeTransform> node;
        /// The frame the node's pose is asked for.
        vn::rptr<const vn::robotics::kinematics::Frame> frame;
        /// The frame the pose is relative to.
        vn::rptr<const vn::robotics::kinematics::Frame> reference;
    };

    /// The object tree as scene nodes; null when there was nothing to draw.
    vn::sptr<vn::graphics::Group> root;
    /// One node per source object, parallel to `SceneSource::objects`; null where nothing was built.
    std::vector<vn::sptr<vn::graphics::Node>> object_nodes;
    /// Geometry leaf -> the document address and owning geometry it was built from.
    std::unordered_map<const vn::graphics::Geometry*, Leaf> leaves;
    /// Every node whose pose comes from the state, in build order; `reposeScene` re-applies them.
    std::vector<PosableEntry> posables;
    /// How many visuals could not be converted (see the class note); never a reason to abort the walk.
    std::size_t skipped_shapes{ 0 };
};

/**
 * @brief Re-poses every node the build recorded from one state: the whole cost of a joint change.
 *
 * @details
 * - A JOINT CHANGE MOVES NODES, IT DOES NOT REPLACE THEM: the geometry, the address tables and the node objects stay
 *   where they are, and only the transforms the document answers are written again. That is what makes a teaching panel's
 *   release a re-pose instead of a rebuild (`G10`).
 * - A POSE HAS ONE SPELLING, `Frame::frameInFrame(frame, reference, state)`: `sceneFromSource` poses through this
 *   function at the end of its walk, so the pose a document is first drawn at and a later one cannot disagree (`G1`).
 * - Only the recorded nodes are touched: a visual's own transform is a fact of the definition (`Visual::tf()`), not of
 *   the state, so nothing here asks about it.
 *
 * @param build The build whose nodes to re-pose; an empty build poses nothing.
 * @param state The state to read; the frames recorded in the build must belong to it.
 */
void reposeScene(const SceneBuild& build, const vn::robotics::kinematics::State& state);

/**
 * @brief Turns one posed scene source into scene nodes and the address tables a view needs.
 *
 * @details
 * - THE SHAPE OF THE RESULT IS THE DOCUMENT'S: one transform node per object (placed relative to its parent object,
 *   or to the source's root frame), one transform node per link inside a device, and one transform node per visual
 *   under the body that owns it. The nodes a pose is asked for are recorded in `posables` and placed by
 *   `reposeScene` from `Frame::frameInFrame` and the document's state; the walk never composes a matrix or reads
 *   a joint value itself.
 * - THIS IS THE ONLY ROBOTICS-TO-GRAPHICS WALK (`C7`): `vn::Graphics` does not know `vn::RoboticsCore` and the
 *   robotics module does not know graphics, so the product plugin - the one image that sees both - owns the
 *   conversion. A device's links and a workcell's objects therefore reach the screen through one function.
 * - A SHAPE BECOMES GEOMETRY THROUGH `geometryFromShape` AND NOTHING ELSE: vertex data, analytic primitives and the
 *   unsupported-shape answer all come from that one bridge.
 * - A MATERIAL IS CONVERTED ONCE PER SOURCE MATERIAL: an inline visual material, or the device library entry a visual
 *   references by name. A visual that states none is left without one, and the view applies its own fallback.
 * - AN EMPTY DOCUMENT YIELDS AN EMPTY BUILD (null root): the caller shows its own blank instead of an empty scene.
 *
 * @param source The document's scene, borrowed for the call.
 * @return The built tree and its address tables.
 */
SceneBuild sceneFromSource(const SceneSource& source);

} // namespace robotstudio
