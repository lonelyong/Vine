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

void Device::init(std::unique_ptr<DeviceData> data)
{
    initDevice(std::move(data));
}

void Device::initDevice(std::unique_ptr<DeviceData> data)
{
    // 先只读地校验新定义: 被拒时设备保持原状, 子类缓存的坐标系(kinematics_、
    // cameras_)也不会指向被释放的关节帧。
    std::vector<raw_ptr<Link>>  new_links;
    std::vector<raw_ptr<Joint>> new_joints;
    std::vector<raw_ptr<Link>>  new_end_links;
    raw_ptr<Link>               new_base_link{ nullptr };

    if (data) {
        // 每个连杆都是图中的节点: incoming_count 用于找基座并拒绝多父,
        // outgoing_joints 记录它指向的关节。
        std::unordered_map<Link*, std::size_t>         incoming_count;
        std::unordered_map<Link*, std::vector<Joint*>> outgoing_joints;

        for (const auto& link : data->links) {
            incoming_count[link.get()] = 0;
        }

        for (const auto& joint : data->joints) {
            // 关节帧必须尚未挂入坐标系树, 提交阶段的 addChild 才不会中途抛出。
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

        // 无关节定义没有链: 全部连杆直接挂到 base_frame, 也没有末端。
        if (data->joints.empty()) {
            for (const auto& link : data->links) {
                new_links.push_back(link.get());
            }
        }
        else {
            // BFS 从基座连杆出发, 得到链序并拒绝环/不连通。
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

    // 提交: 旧定义即将释放, 先处理所有借用了它坐标系的指针。
    // 直接挂在旧关节帧上的场景对象移到底座; 底座由 SceneObject 持有, 活过本次重配置。
    if (workcell_) {
        for (auto* const object : workcell_->objects()) {
            if (object == this) {
                continue;
            }
            auto* const parent = object->baseFrame()->parent();
            if (!parent || std::find(frames_.begin(), frames_.end(), parent) == frames_.end()) {
                continue;
            }
            if (!workcell_->changeObjectParent(object, base_frame_.get())) {
                throw std::logic_error("Device::initDevice, a mounted object cannot be re-parented onto the base frame.");
            }
        }
    }

    // Frame 析构不会把自己从父坐标系摘除, 所以旧关节要先摘下来, 存活的底座才不残留死指针。
    for (auto* const joint : joints_) {
        if (auto* const parent = joint->parent()) {
            parent->removeChild(joint);
        }
    }
    for (auto* const link : links_) {
        link->setDevice(nullptr);
    }

    // 新链挂入坐标系树: 基座连杆接底座, 关节接父连杆的基坐标系。
    if (new_base_link) {
        new_base_link->setParentFrame(base_frame_.get());
        for (auto* const joint : new_joints) {
            joint->childLink()->setParentFrame(joint);
        }
        for (auto* const joint : new_joints) {
            joint->parentLink()->baseFrame()->addChild(joint);
        }
        for (auto* const link : new_links) {
            link->setDevice(this);
        }
    }

    owned_data_ = std::move(data);

    // 定义数据可指定设备类型(如加载出的 Manipulator/ExternalAxis), 未指定时保留子类默认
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
    frames_.push_back(base_frame_.get());
    for (auto* const joint : joints_) {
        frames_.push_back(joint);
    }

    is_valid_ = owned_data_ != nullptr;
}

kinematics::Q Device::getQ(const kinematics::State& state) const
{
    kinematics::Q q;
    for (const auto* const joint : joints_) {
        q.append(state.qstate(base_frame_.get()).getQ(joint));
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
        state.qstate(base_frame_.get()).setQ(joint, q.subQ(offset, dof));
        offset += dof;
    }
}

void DeviceData::copyBaseFrom(const DeviceData& other)
{
    metadata  = other.metadata;
    kind      = other.kind;
    materials = other.materials;

    // 深拷贝连杆并建立 旧->新 映射
    std::unordered_map<const Link*, Link*> link_map;
    links.reserve(other.links.size());
    for (const auto& link : other.links) {
        auto clone = std::make_unique<Link>(link->name());
        clone->copyFrom(*link);
        link_map[link.get()] = clone.get();
        links.push_back(std::move(clone));
    }

    // 深拷贝关节并重绑父/子连杆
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
