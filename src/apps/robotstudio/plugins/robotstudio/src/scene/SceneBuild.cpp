#include "SceneBuild.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <vine/String.hpp>
#include <vine/models/Material.hpp>
#include <vine/Ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/State.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/IRigidBody.hpp>
#include <vine/robotics/workcell/RigidObject.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Visual.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/PositionAttitudeTransform.hpp>
#include <vine/graphics/SceneBuild.hpp>

namespace robotstudio
{

namespace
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
vn::sptr<vn::graphics::Material>
materialFor(const vn::robotics::workcell::Visual& visual, const vn::robotics::workcell::Device* device,
            std::unordered_map<const vn::models::Material*, vn::sptr<vn::graphics::Material>>& cache)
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
    vn::sptr<vn::graphics::Material> converted = vn::graphics::materialFrom(*source);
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
std::size_t addVisuals(vn::graphics::Group& parent, const vn::robotics::workcell::IRigidBody& body,
                       const vn::robotics::workcell::Device* device, std::uint32_t object_index,
                       std::uint32_t link_index, SceneBuild& build,
                       std::unordered_map<const vn::models::Material*, vn::sptr<vn::graphics::Material>>& material_cache)
{
    std::size_t added = 0;
    const std::vector<vn::robotics::workcell::Visual>& visuals = body.visuals();
    for (std::size_t visual_index = 0; visual_index < visuals.size(); ++visual_index) {
        const vn::robotics::workcell::Visual& visual = visuals[visual_index];
        if (visual.shape() == nullptr) {
            ++build.skipped_shapes;
            continue;
        }
        vn::sptr<vn::graphics::Geometry> geometry = vn::graphics::geometryFromShape(*visual.shape());
        if (geometry == nullptr) {
            ++build.skipped_shapes;
            continue;
        }
        geometry->setName(visual.shape()->name());
        if (vn::sptr<vn::graphics::Material> material = materialFor(visual, device, material_cache)) {
            geometry->setMaterial(material);
        }

        auto node = vn::make_shared<vn::graphics::PositionAttitudeTransform>();
        node->setName(visual.shape()->name());
        node->setTransform(visual.tf());
        node->addChild(geometry);

        build.leaves.emplace(geometry.get(), SceneBuild::Leaf{
                                                  .geometry = geometry.get(),
                                                  .address  = SceneBuild::LeafEntry{
                                                    .object = object_index,
                                                    .link   = link_index,
                                                    .visual = static_cast<std::uint32_t>(visual_index),
                                                  },
                                                });
        parent.addChild(node);
        ++added;
    }
    return added;
}

} // namespace

void reposeScene(const SceneBuild& build, const vn::robotics::kinematics::State& state)
{
    for (const SceneBuild::PosableEntry& entry : build.posables) {
        entry.node->setTransform(vn::robotics::kinematics::Frame::frameInFrame(entry.frame, entry.reference, state));
    }
}

SceneBuild sceneFromSource(const SceneSource& source)
{
    SceneBuild build;
    if (source.state == nullptr || source.root == nullptr) {
        return build;
    }
    const vn::robotics::kinematics::State& state = *source.state;

    build.root = vn::make_shared<vn::graphics::Group>();
    build.root->setName(vn::String(u8"scene"));
    build.object_nodes.assign(source.objects.size(), nullptr);

    std::unordered_map<const vn::robotics::workcell::SceneObject*, std::size_t> object_indices;
    object_indices.reserve(source.objects.size());
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        if (source.objects[index] != nullptr) {
            object_indices.emplace(source.objects[index], index);
        }
    }

    std::unordered_map<const vn::models::Material*, vn::sptr<vn::graphics::Material>> material_cache;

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
        auto node = vn::make_shared<vn::graphics::PositionAttitudeTransform>();
        node->setName(object->name());
        build.object_nodes[index] = node;
        build.posables.push_back(SceneBuild::PosableEntry{
          .node      = node.get(),
          .frame     = object->baseFrame(),
          .reference = reference,
        });
    }

    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::sptr<vn::graphics::Node>& node = build.object_nodes[index];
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
            const std::vector<vn::rptr<vn::robotics::workcell::Link>> links = device->links();
            for (std::size_t link_index = 0; link_index < links.size(); ++link_index) {
                const vn::rptr<vn::robotics::workcell::Link> link = links[link_index];
                if (link == nullptr || link->baseFrame() == nullptr) {
                    continue;
                }
                auto link_node = vn::make_shared<vn::graphics::PositionAttitudeTransform>();
                link_node->setName(link->name());
                build.posables.push_back(SceneBuild::PosableEntry{
                  .node      = link_node.get(),
                  .frame     = link->baseFrame(),
                  .reference = object->baseFrame(),
                });
                (void)addVisuals(*link_node, *link, device, object_index,
                                 static_cast<std::uint32_t>(link_index), build, material_cache);
                // ALWAYS attach the node: `posables` already names it, and a link whose visuals cannot be converted
                // (or a brand-new link with no geometry yet) must keep the node alive for `reposeScene`. Dropping
                // it here would leave a raw pointer to a freed node in the build (G10, G11).
                group->addChild(link_node);
            }
            continue;
        }

        if (const auto* rigid = dynamic_cast<const vn::robotics::workcell::RigidObject*>(object)) {
            (void)addVisuals(*group, *rigid, nullptr, object_index, kNoLink, build, material_cache);
        }
    }

    // Attach after every node exists: a child may be listed before its parent, and the pose above already accounts for
    // the nesting, so attachment order carries no meaning.
    for (std::size_t index = 0; index < source.objects.size(); ++index) {
        const vn::sptr<vn::graphics::Node>& node = build.object_nodes[index];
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
