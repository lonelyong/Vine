#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <vine/intrusive_ptr.hpp>
#include <vine/models/Material.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/RigidBody.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Visual.hpp>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/graphics/SceneBuild.hpp>

#include "RoboticsDocument.hpp"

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

    /// One node whose pose the document's state answers, with the two frames the pose is asked between.
    struct PosableEntry {
        /// The transform node to pose; owned by `root`, so it lives exactly as long as the tree does.
        vn::raw_ptr<vn::graphics::PositionAttitudeTransform> node;
        /// The frame the node's pose is asked for.
        vn::raw_ptr<const vn::robotics::kinematics::Frame> frame;
        /// The frame the pose is relative to.
        vn::raw_ptr<const vn::robotics::kinematics::Frame> reference;
    };

    /// The object tree as scene nodes; null when there was nothing to draw.
    vn::intrusive_ptr<vn::graphics::Group> root;
    /// One node per source object, parallel to `SceneSource::objects`; null where nothing was built.
    std::vector<vn::intrusive_ptr<vn::graphics::Node>> object_nodes;
    /// Geometry leaf -> the document address it was built from.
    std::unordered_map<const vn::graphics::Geometry*, LeafEntry> leaves;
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
inline void reposeScene(const SceneBuild& build, const vn::robotics::kinematics::State& state)
{
    for (const SceneBuild::PosableEntry& entry : build.posables) {
        entry.node->setTransform(vn::robotics::kinematics::Frame::frameInFrame(entry.frame, entry.reference, state));
    }
}

namespace detail
{

/**
 * @brief Answers the graphics material one visual draws with.
 *
 * @details
 * - The source is the visual's inline material, or - when it left the material to the device - the device's material
 *   library entry its `materialName()` names. The lookup lives here because a visual that references by name does not
 *   own the material, so only the walk that knows the owning device can answer it.
 * - One source material becomes ONE graphics material: the cache is what lets the backend batch the draws that share
 *   it, and it keeps a material used by ten links from being converted ten times.
 *
 * @param visual The visual to answer for.
 * @param device The device that owns the visual's link, or null for a rigid object.
 * @param cache  One conversion's material cache, keyed by the source material's identity.
 * @return The graphics material, or null when the visual states none.
 */
inline vn::intrusive_ptr<vn::graphics::Material>
materialFor(const vn::robotics::workcell::Visual& visual, const vn::robotics::workcell::Device* device,
            std::unordered_map<const vn::models::Material*, vn::intrusive_ptr<vn::graphics::Material>>& cache)
{
    const vn::models::Material* source = visual.material().get();
    if (source == nullptr && device != nullptr && !visual.materialName().empty()) {
        for (const vn::robotics::workcell::DeviceMaterial& entry : device->materials()) {
            if (entry.material != nullptr && entry.name == visual.materialName()) {
                source = entry.material.get();
                break;
            }
        }
    }
    if (source == nullptr) {
        return nullptr;
    }
    const auto existing = cache.find(source);
    if (existing != cache.end()) {
        return existing->second;
    }
    vn::intrusive_ptr<vn::graphics::Material> converted = vn::graphics::materialFrom(*source);
    if (converted != nullptr) {
        cache.emplace(source, converted);
    }
    return converted;
}

/**
 * @brief Adds one body's visuals under a scene node, one transform node per visual.
 *
 * @details
 * - A visual's transform is relative to the body's root frame - the link's base frame, or the rigid object's - so the
 *   node this adds sits directly under the node built for that body.
 * - A visual whose shape the graphics layer cannot convert is counted and skipped; the rest of the body still draws.
 *
 * @param parent         The body's scene node.
 * @param body           The visuals to add.
 * @param device         The device that owns the body, or null for a rigid object.
 * @param object_index   Index of the object in `SceneSource::objects`.
 * @param link_index     Index of the link inside the device, or `kNoLink`.
 * @param build          The build receiving the leaves.
 * @param material_cache One conversion's material cache.
 * @return How many geometry leaves were added.
 */
inline std::size_t addVisuals(vn::graphics::Group& parent, const vn::robotics::workcell::RigidBody& body,
                              const vn::robotics::workcell::Device* device, std::uint32_t object_index,
                              std::uint32_t link_index, SceneBuild& build,
                              std::unordered_map<const vn::models::Material*, vn::intrusive_ptr<vn::graphics::Material>>& material_cache)
{
    std::size_t added = 0;
    const std::vector<vn::robotics::workcell::Visual>& visuals = body.visuals();
    for (std::size_t visual_index = 0; visual_index < visuals.size(); ++visual_index) {
        const vn::robotics::workcell::Visual& visual = visuals[visual_index];
        if (visual.shape() == nullptr) {
            ++build.skipped_shapes;
            continue;
        }
        vn::intrusive_ptr<vn::graphics::Geometry> geometry = vn::graphics::geometryFromShape(*visual.shape());
        if (geometry == nullptr) {
            ++build.skipped_shapes;
            continue;
        }
        geometry->setName(visual.shape()->name());
        if (vn::intrusive_ptr<vn::graphics::Material> material = materialFor(visual, device, material_cache)) {
            geometry->setMaterial(material);
        }

        auto node = vn::make_intrusive<vn::graphics::PositionAttitudeTransform>();
        node->setName(visual.shape()->name());
        node->setTransform(visual.tf());
        node->addChild(geometry);

        build.leaves.emplace(geometry.get(), SceneBuild::LeafEntry{
                                                  .object = object_index,
                                                  .link   = link_index,
                                                  .visual = static_cast<std::uint32_t>(visual_index),
                                                });
        parent.addChild(node);
        ++added;
    }
    return added;
}

} // namespace detail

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
inline SceneBuild sceneFromSource(const SceneSource& source)
{
    SceneBuild build;
    if (source.state == nullptr || source.root == nullptr) {
        return build;
    }
    const vn::robotics::kinematics::State& state = *source.state;

    build.root = vn::make_intrusive<vn::graphics::Group>();
    build.root->setName(vn::String(u8"scene"));
    build.object_nodes.assign(source.objects.size(), nullptr);

    std::unordered_map<const vn::robotics::workcell::SceneObject*, std::size_t> object_indices;
    object_indices.reserve(source.objects.size());
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        if (source.objects[index] != nullptr) {
            object_indices.emplace(source.objects[index], index);
        }
    }

    std::unordered_map<const vn::models::Material*, vn::intrusive_ptr<vn::graphics::Material>> material_cache;

    // One node per object, placed relative to its parent object's node when that object is part of this source, and
    // relative to the root frame otherwise. The parent is resolved first so the tree keeps the document's nesting -
    // hiding an object then hides what is mounted on it.
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::robotics::workcell::SceneObject* object = source.objects[index];
        if (object == nullptr || object->baseFrame() == nullptr) {
            continue;
        }
        const vn::robotics::kinematics::Frame* reference = source.root;
        if (const vn::robotics::workcell::SceneObject* parent = object->parentObject()) {
            if (parent != object) {
                const auto found = object_indices.find(parent);
                if (found != object_indices.end() && parent->baseFrame() != nullptr) {
                    reference = parent->baseFrame();
                }
            }
        }
        auto node = vn::make_intrusive<vn::graphics::PositionAttitudeTransform>();
        node->setName(object->name());
        build.object_nodes[index] = node;
        build.posables.push_back(SceneBuild::PosableEntry{
          .node      = node.get(),
          .frame     = object->baseFrame(),
          .reference = reference,
        });
    }

    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::graphics::NodePtr& node = build.object_nodes[index];
        if (node == nullptr) {
            continue;
        }
        auto* group = dynamic_cast<vn::graphics::Group*>(node.get());
        if (group == nullptr) {
            continue;
        }
        const vn::robotics::workcell::SceneObject* object = source.objects[index];
        const std::uint32_t object_index = static_cast<std::uint32_t>(index);

        if (const auto* device = dynamic_cast<const vn::robotics::workcell::Device*>(object)) {
            // A device is drawn link by link: its links are the bodies that move, and a link's frame is already a child
            // of the device's base frame in the coordinate tree.
            const std::vector<vn::raw_ptr<vn::robotics::workcell::Link>> links = device->links();
            for (std::size_t link_index = 0; link_index < links.size(); ++link_index) {
                const vn::raw_ptr<vn::robotics::workcell::Link> link = links[link_index];
                if (link == nullptr || link->baseFrame() == nullptr) {
                    continue;
                }
                auto link_node = vn::make_intrusive<vn::graphics::PositionAttitudeTransform>();
                link_node->setName(link->name());
                build.posables.push_back(SceneBuild::PosableEntry{
                  .node      = link_node.get(),
                  .frame     = link->baseFrame(),
                  .reference = object->baseFrame(),
                });
                (void)detail::addVisuals(*link_node, link->body(), device, object_index,
                                         static_cast<std::uint32_t>(link_index), build, material_cache);
                // ALWAYS attach the node: `posables` already names it, and a link whose visuals cannot be converted
                // (or a brand-new link with no geometry yet) must keep the node alive for `reposeScene`. Dropping
                // it here would leave a raw pointer to a freed node in the build (G10, G11).
                group->addChild(link_node);
            }
            continue;
        }

        if (const auto* rigid = dynamic_cast<const vn::robotics::workcell::RigidObject*>(object)) {
            (void)detail::addVisuals(*group, rigid->body(), nullptr, object_index, kNoLink, build, material_cache);
        }
    }

    // Attach after every node exists: a child may be listed before its parent, and the pose above already accounts for
    // the nesting, so attachment order carries no meaning.
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::graphics::NodePtr& node = build.object_nodes[index];
        if (node == nullptr) {
            continue;
        }
        const vn::robotics::workcell::SceneObject* parent = source.objects[index]->parentObject();
        const auto found = parent != nullptr ? object_indices.find(parent) : object_indices.end();
        if (parent != nullptr && parent != source.objects[index] && found != object_indices.end() &&
            build.object_nodes[found->second] != nullptr) {
            auto* parent_group = dynamic_cast<vn::graphics::Group*>(build.object_nodes[found->second].get());
            if (parent_group != nullptr) {
                parent_group->addChild(node);
                continue;
            }
        }
        build.root->addChild(node);
    }

    // Every node exists now, so the one posing rule runs once over the whole tree.
    reposeScene(build, state);
    return build;
}

} // namespace robotstudio
