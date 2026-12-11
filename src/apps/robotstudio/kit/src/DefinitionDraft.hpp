#pragma once

#include <memory>
#include <utility>

#include <vine/String.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/models/Material.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <robotstudio/kit/DeviceEdit.hpp>

/**
 * @brief The private half every definition edit shares: one clone of the definition and the rules that walk it.
 *
 * @details
 * - ONE DRAFT FOR EVERY VERB: a definition is immutable once `Device::init()` owns it, so an edit always works on a
 *   deep clone and hands a complete new definition back; sharing the clone, the link/joint lookups and the
 *   base/child rules here is what keeps two edit families (device structure, scanner parts) from growing two
 *   subtly different copies (`G1`, `G10`).
 * - THE HEADER HOLDS NO RULE OF ITS OWN: every function here answers a question about the CLONE (`link`, `carrier`,
 *   `descendsFrom`), and the verb that asks decides what the answer means; a refusal still belongs to the public
 *   edit (`G12`).
 * - `visualReferences()` lives here because the draft rebinds a replaced material onto the visuals that reference it,
 *   and the removal rule asks the same question (`P11`).
 */
namespace robotstudio::kit::detail
{

/**
 * @brief Whether one visual references a material library entry, by its resolved pointer or by its name.
 *
 * @details
 * - A definition loaded from a package carries both facts (`XmlIOBase` sets the name and the resolved object); one built
 *   by hand may carry only one of them, so either match counts. This is the ONE predicate the removal rule and the
 *   panel's usage count share (`G1`).
 *
 * @param visual   The visual to check.
 * @param material The entry's material object; may be null.
 * @param name     The entry's name; may be empty.
 * @return true when the visual draws with the entry.
 */
inline bool visualReferences(const vn::robotics::workcell::Visual& visual, const vn::models::Material* material,
                             const vn::String& name)
{
    return (material != nullptr && visual.material().get() == material) ||
           (!name.empty() && visual.materialName() == name);
}

/**
 * @brief Answers a refused edit with its sentence.
 *
 * @details
 * - A refusal is the same value in every verb - no definition, no change, one sentence - so its constructor is stated
 *   once, beside `Draft::take()` / `Draft::unchanged()`, which build the two answers an edit can give instead (`G1`).
 *
 * @param reason The complete sentence to show.
 * @return A result carrying no definition.
 */
inline DefinitionEditResult refuse(vn::String reason)
{
    return { nullptr, false, std::move(reason) };
}

/**
 * @brief One edit's private draft: a deep clone plus the name/relationship lookups every verb needs.
 *
 * @details
 * - This is the reference builder's `VBuilderBase` idea reduced to one edit: the live definition is never mutated,
 *   and every verb shares the same clone, the same link/joint lookup and the same base/child rules (`G1`, `G10`).
 * - `take()` and `unchanged()` both hand the draft over; the difference is the `changed` flag the caller uses to
 *   decide whether installing it makes sense.
 */
class Draft {
  public:
    /**
     * @brief Clones one device's definition, or starts an empty one for an uninitialised device.
     *
     * @param device The device whose definition is edited; borrowed.
     */
    explicit Draft(const vn::robotics::workcell::Device& device)
      : data_(device.data() != nullptr ? device.data()->clone()
                                       : std::make_unique<vn::robotics::workcell::DeviceData>())
    {}

  public:
    /// The definition being edited.
    vn::robotics::workcell::DeviceData& data() const
    {
        return *data_;
    }

    /**
     * @brief Finds one link by name.
     *
     * @param name The link name.
     * @return The link, or null when the definition has none by that name.
     */
    vn::robotics::workcell::Link* link(const vn::String& name) const
    {
        for (const auto& link : data_->links) {
            if (link != nullptr && link->name() == name) {
                return link.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief Finds one joint by name.
     *
     * @param name The joint name.
     * @return The joint, or null when the definition has none by that name.
     */
    vn::robotics::workcell::Joint* joint(const vn::String& name) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->name() == name) {
                return joint.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief The joint that carries one link (the joint whose child it is).
     *
     * @param link The link.
     * @return The carrying joint, or null for the base link.
     */
    vn::robotics::workcell::Joint* carrier(const vn::robotics::workcell::Link& link) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->childLink() == &link) {
                return joint.get();
            }
        }
        return nullptr;
    }

    /**
     * @brief Whether a link is the chain's root.
     *
     * @param link The link.
     * @return true when no joint carries it.
     */
    bool isBase(const vn::robotics::workcell::Link& link) const
    {
        return carrier(link) == nullptr;
    }

    /**
     * @brief Finds one material library entry by name.
     *
     * @param name The material name.
     * @return The entry, or null when the library has none by that name.
     */
    vn::robotics::workcell::DeviceMaterial* material(const vn::String& name) const
    {
        for (auto& entry : data_->materials) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }

    /**
     * @brief Moves every visual that referenced a material onto its replacement object.
     *
     * @details
     * - A library material is shared by pointer with the visuals that resolved it, so replacing an entry without this
     *   rebind would leave the installed definition drawing from the old object (`P11`). A visual that referenced the
     *   entry by name keeps its name and gets the new pointer; an inline visual keeps its empty name.
     *
     * @param previous      The old material object; may be null.
     * @param previous_name The old entry name; may be empty.
     * @param next          The replacement object.
     */
    void rebindMaterial(const vn::models::Material* previous, const vn::String& previous_name,
                        const vn::intrusive_ptr<vn::models::Material>& next)
    {
        for (auto& link : data_->links) {
            if (link == nullptr) {
                continue;
            }
            for (vn::robotics::workcell::Visual& visual : link->visuals()) {
                if (!visualReferences(visual, previous, previous_name)) {
                    continue;
                }
                const bool named = !previous_name.empty() && visual.materialName() == previous_name;
                visual.setMaterial(next);
                if (named) {
                    visual.setMaterialName(next->name());
                }
            }
        }
    }

    /**
     * @brief Whether any joint hangs a child link under this link.
     *
     * @param link The link.
     * @return true when the link is a parent of another link.
     */
    bool hasChildren(const vn::robotics::workcell::Link& link) const
    {
        for (const auto& joint : data_->joints) {
            if (joint != nullptr && joint->parentLink() == &link) {
                return true;
            }
        }
        return false;
    }

    /**
     * @brief Whether a link is another or hangs below it in the definition's chain.
     *
     * @param candidate The link to test.
     * @param ancestor  The link that must be the candidate itself or above it.
     * @return true when `candidate` is `ancestor` or descends from it.
     */
    bool descendsFrom(const vn::robotics::workcell::Link& candidate, const vn::robotics::workcell::Link& ancestor) const
    {
        const vn::robotics::workcell::Link* current = &candidate;
        while (current != nullptr) {
            if (current == &ancestor) {
                return true;
            }
            const vn::robotics::workcell::Joint* const joint = carrier(*current);
            if (joint == nullptr) {
                return false; // the base link: nothing hangs above it
            }
            current = joint->parentLink();
        }
        return false;
    }

    /**
     * @brief Removes the joint that carries one link; an un-carried link is left alone.
     *
     * @param link The link being removed.
     */
    void eraseCarrier(const vn::robotics::workcell::Link& link)
    {
        auto& joints = data_->joints;
        joints.erase(std::remove_if(joints.begin(), joints.end(),
                                    [&link](const auto& joint) { return joint != nullptr && joint->childLink() == &link; }),
                     joints.end());
    }

    /**
     * @brief Removes one link from the definition.
     *
     * @param link The link being removed.
     */
    void eraseLink(const vn::robotics::workcell::Link& link)
    {
        auto& links = data_->links;
        links.erase(std::remove_if(links.begin(), links.end(), [&link](const auto& candidate) { return candidate.get() == &link; }),
                    links.end());
    }

    /// Hands the changed definition to the caller.
    DefinitionEditResult take()
    {
        return { std::move(data_), true, {} };
    }

    /// Hands an unchanged definition to the caller, which must not install it.
    DefinitionEditResult unchanged()
    {
        return { std::move(data_), false, {} };
    }

  private:
    std::unique_ptr<vn::robotics::workcell::DeviceData> data_;
};

} // namespace robotstudio::kit::detail
