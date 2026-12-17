#include <vine/robotics/workcell/Device.hpp>

#include <algorithm>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include <vine/robotics/workcell/Workcell.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

const String& Device::modelName() const
{
    static const String s_empty;
    return owned_data_ ? owned_data_->metadata.model : s_empty;
}

const DeviceMetadata& Device::metadata() const
{
    static const DeviceMetadata s_empty;
    return owned_data_ ? owned_data_->metadata : s_empty;
}

const DeviceData::AdditionalParameters& Device::additionalParameters() const
{
    static const DeviceData::AdditionalParameters s_empty;
    return owned_data_ ? owned_data_->additional_parameters : s_empty;
}

void Device::setAdditionalParameters(const DeviceData::AdditionalParameters& parameters)
{
    if (DeviceData* const data = editableData()) {
        data->additional_parameters = parameters;
    }
}

void Device::init(std::unique_ptr<DeviceData> data)
{
    initDevice(std::move(data));
}

void Device::initDevice(std::unique_ptr<DeviceData> data)
{
    // Validate the new definition read-only first: a rejected definition leaves the device as it was, and the frames
    // the subclass caches (kinematics_, cameras_) never point at released joint frames.
    std::vector<raw_ptr<Link>>  new_links;
    std::vector<raw_ptr<Joint>> new_joints;
    std::vector<raw_ptr<Link>>  new_end_links;
    raw_ptr<Link>               new_base_link{ nullptr };

    if (data) {
        // Every link is a node of the graph: incoming_count finds the base and refuses a second parent, and
        // outgoing_joints records the joints it points at.
        std::unordered_map<Link*, std::size_t>         incoming_count;
        std::unordered_map<Link*, std::vector<Joint*>> outgoing_joints;

        for (const auto& link : data->links) {
            incoming_count[link.get()] = 0;
        }

        for (const auto& joint : data->joints) {
            // A joint frame must not be attached to the frame tree yet, so the commit phase's addChild cannot throw half-way.
            if (joint->parent()) {
                throw std::logic_error("Device::initDevice, a joint definition is already attached to a frame.");
            }
            Link* const parent_link = joint->parentLink();
            Link* const child_link  = joint->childLink();
            if (!parent_link || !child_link) {
                throw std::logic_error("Device::initDevice, a joint references a null link.");
            }
            if (!incoming_count.contains(parent_link) || !incoming_count.contains(child_link)) {
                throw std::logic_error("Device::initDevice, a joint references an undeclared link.");
            }
            ++incoming_count[child_link];
            outgoing_joints[parent_link].push_back(joint.get());
        }

        for (const auto& [link, count] : incoming_count) {
            if (count == 0) {
                if (new_base_link) {
                    throw std::logic_error("Device::initDevice, multiple base links found.");
                }
                new_base_link = link;
            }
            else if (count > 1) {
                throw std::logic_error("Device::initDevice, a link has multiple parent joints.");
            }
        }
        if (!new_base_link) {
            throw std::logic_error("Device::initDevice, no base link found.");
        }

        new_links.reserve(data->links.size());
        new_joints.reserve(data->joints.size());

        // A definition without joints has no chain: every link hangs directly on base_frame, and there is no end.
        if (data->joints.empty()) {
            for (const auto& link : data->links) {
                new_links.push_back(link.get());
            }
        }
        else {
            // BFS from the base link yields the chain order and refuses a cycle or a disconnected graph.
            std::queue<Link*>         queue;
            std::unordered_set<Link*> visited;
            queue.push(new_base_link);
            visited.insert(new_base_link);

            while (!queue.empty()) {
                Link* const link = queue.front();
                queue.pop();
                new_links.push_back(link);

                for (Joint* const joint : outgoing_joints[link]) {
                    Link* const child_link = joint->childLink();
                    if (!visited.insert(child_link).second) {
                        throw std::logic_error("Device::initDevice, cycle detected in the kinematic chain.");
                    }
                    new_joints.push_back(joint);
                    queue.push(child_link);
                }
            }

            if (visited.size() != incoming_count.size()) {
                throw std::logic_error("Device::initDevice, the kinematic chain is not connected.");
            }

            for (auto* const link : new_links) {
                if (outgoing_joints[link].empty()) {
                    new_end_links.push_back(link);
                }
            }
        }
    }

    // Commit: the old definition is about to be released, so every pointer that borrowed its frames is handled first.
    // A scene object hanging directly on an old joint frame moves to the base frame; the base frame belongs to the
    // SceneObject and outlives this reconfiguration.
    if (workcell_) {
        for (auto* const object : workcell_->objects()) {
            if (object == this) {
                continue;
            }
            auto* const parent = object->baseFrame()->parent();
            if (!parent || std::find(frames_.begin(), frames_.end(), parent) == frames_.end()) {
                continue;
            }
            if (!workcell_->changeObjectParent(object, owned_base_frame_.get())) {
                throw std::logic_error("Device::initDevice, a mounted object cannot be re-parented onto the base frame.");
            }
        }
    }

    // A Frame's destructor does not detach it from its parent, so the old joints are detached first and a surviving frame keeps no dead pointer.
    for (auto* const joint : joints_) {
        if (auto* const parent = joint->parent()) {
            parent->removeChild(joint);
        }
    }
    for (auto* const link : links_) {
        link->setDevice(nullptr);
    }

    // Attach the new chain to the frame tree: the base link to the base frame, each joint to its parent link's base frame.
    if (new_base_link) {
        new_base_link->setBaseFrame(owned_base_frame_.get());
        for (auto* const joint : new_joints) {
            joint->childLink()->setBaseFrame(joint);
        }
        for (auto* const joint : new_joints) {
            joint->parentLink()->baseFrame()->addChild(joint);
        }
        for (auto* const link : new_links) {
            link->setDevice(this);
        }
    }

    owned_data_ = std::move(data);

    // The definition may name the device kind (a loaded Manipulator/ExternalAxis); when it does not, the subclass
    // default stands. Reset to that default first, so a re-init with a silent definition cannot keep the kind a
    // previous definition named.
    device_kind_ = default_device_kind_;
    if (owned_data_ && owned_data_->kind != DeviceKind::Other) {
        device_kind_ = owned_data_->kind;
    }

    links_  = std::move(new_links);
    joints_ = std::move(new_joints);

    ends_.clear();
    ends_.reserve(new_end_links.size());
    for (auto* const link : new_end_links) {
        ends_.push_back(link->baseFrame());
    }

    frames_.clear();
    frames_.reserve(1 + joints_.size());
    frames_.push_back(owned_base_frame_.get());
    for (auto* const joint : joints_) {
        frames_.push_back(joint);
    }

    is_valid_ = owned_data_ != nullptr;
}

kinematics::Q Device::getQ(const kinematics::State& state) const
{
    kinematics::Q q;
    for (const auto* const joint : joints_) {
        const std::size_t jdof = joint->dofInfos().size();
        if (jdof == 0) {
            // A fixed joint owns no slot in the joint vector (setQ skips it for the same reason).
            continue;
        }
        const kinematics::Q jq = state.qstate(owned_base_frame_.get()).getQ(joint);
        if (jq.size() == jdof) {
            q.append(jq);
        }
        else {
            // A joint absent from the state keeps its slot and reads zero, so the following joints do not shift.
            for (std::size_t i = 0; i < jdof; ++i) {
                q.append(0.0);
            }
        }
    }
    return q;
}

void Device::setQ(const kinematics::Q& q, kinematics::State& state)
{
    if (!is_valid_) {
        throw std::logic_error("Device::setQ, the device is invalid.");
    }
    // The whole size is checked before the first joint is written: a rejected vector must not leave a half-written state.
    std::size_t expected = 0;
    for (const auto* const joint : joints_) {
        expected += joint->dofInfos().size();
    }
    if (q.size() != expected) {
        throw std::invalid_argument("Device::setQ, q.size() does not match the device dof.");
    }
    std::size_t offset = 0;
    for (auto* const joint : joints_) {
        const std::size_t dof = joint->dofInfos().size();
        if (dof == 0) {
            // A joint with no dof owns no value in the vector, so there is nothing to write: QState registers only
            // the frames that carry values, and a fixed joint (a flange, a tool plate) is a frame, not a degree of
            // freedom. Skipping it is what makes a real chain - which ends in exactly such a joint - poseable.
            continue;
        }
        state.qstate(owned_base_frame_.get()).setQ(joint, q.subQ(offset, dof));
        offset += dof;
    }
}

void DeviceData::copyBaseFrom(const DeviceData& other)
{
    metadata  = other.metadata;
    kind      = other.kind;
    materials = other.materials;
    additional_parameters = other.additional_parameters;

    // Deep-copy the links and build the old -> new map.
    std::unordered_map<const Link*, Link*> link_map;
    links.reserve(other.links.size());
    for (const auto& link : other.links) {
        auto clone = std::make_unique<Link>(link->name());
        clone->copyFrom(*link);
        link_map[link.get()] = clone.get();
        links.push_back(std::move(clone));
    }

    // Deep-copy the joints and rebind their parent / child links.
    joints.reserve(other.joints.size());
    for (const auto& joint : other.joints) {
        auto clone = joint->clone();
        if (joint->parentLink()) {
            clone->setParentLink(link_map.at(joint->parentLink()));
        }
        if (joint->childLink()) {
            clone->setChildLink(link_map.at(joint->childLink()));
        }
        joints.push_back(std::move(clone));
    }
}

std::unique_ptr<DeviceData> DeviceData::clone() const
{
    auto out = std::make_unique<DeviceData>();
    out->copyBaseFrom(*this);
    return out;
}

VN_ROBOTICS_WORKCELL_NS_END
