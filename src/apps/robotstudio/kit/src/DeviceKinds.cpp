#include <robotstudio/kit/DeviceKinds.hpp>

#include <memory>
#include <utility>

#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/Scanner.hpp>

namespace robotstudio::kit
{

namespace
{

/**
 * @brief Builds the one definition shape every kind starts from: a base link, no joint.
 *
 * @details
 * - A definition without joints has no chain end, so the device is valid but has no end frame until `addLink()`
 *   grows the first joint; that is the same state the reference builder starts a new device in.
 * - The DATA and the DEVICE class are what a kind chooses; the shape it starts from is one for every kind, so a
 *   scanner and a motion kind share this construction instead of stating it twice (`G1`, `G12`).
 *
 * @tparam Data   The definition data the kind stores (`DeviceData`, or `ScannerData` for a scanner).
 * @tparam Device The device class that reads it (`MotionDevice`, `Scanner`).
 *
 * @param name The device name; also the metadata name.
 * @param kind The kind the definition stores.
 * @return The new device, never null.
 */
template <typename Data, typename Device>
std::unique_ptr<vn::robotics::workcell::Device> newDevice(const vn::String& name,
                                                          vn::robotics::workcell::DeviceKind kind)
{
    auto definition           = std::make_unique<Data>();
    definition->kind          = kind;
    definition->metadata.name = name;
    definition->links.push_back(std::make_unique<vn::robotics::workcell::Link>(vn::String(kBaseLinkName)));

    auto device = std::make_unique<Device>(name);
    device->init(std::move(definition));
    return device;
}

std::unique_ptr<vn::robotics::workcell::Device> newManipulator(const vn::String& name)
{
    return newDevice<vn::robotics::workcell::DeviceData, vn::robotics::workcell::MotionDevice>(
      name, vn::robotics::workcell::DeviceKind::Manipulator);
}

std::unique_ptr<vn::robotics::workcell::Device> newExternalAxis(const vn::String& name)
{
    return newDevice<vn::robotics::workcell::DeviceData, vn::robotics::workcell::MotionDevice>(
      name, vn::robotics::workcell::DeviceKind::ExternalAxis);
}

std::unique_ptr<vn::robotics::workcell::Device> newPositioner(const vn::String& name)
{
    return newDevice<vn::robotics::workcell::DeviceData, vn::robotics::workcell::MotionDevice>(
      name, vn::robotics::workcell::DeviceKind::Positioner);
}

/// A scanner stores a `ScannerData` and reads it through `Scanner`, which rebuilds its part views on install (`2.46`).
std::unique_ptr<vn::robotics::workcell::Device> newScanner(const vn::String& name)
{
    return newDevice<vn::robotics::workcell::ScannerData, vn::robotics::workcell::Scanner>(
      name, vn::robotics::workcell::DeviceKind::Scanner);
}

} // namespace

std::span<const DeviceKindInfo> deviceKinds()
{
    // One row per buildable kind, in the order the reference tool's New menu offers them; a kind whose factory lands
    // later is one row here and nothing else changes.
    static const DeviceKindInfo kinds[] = {
        { vn::String(u8"manipulator"), vn::robotics::workcell::DeviceKind::Manipulator, &newManipulator },
        { vn::String(u8"external_axis"), vn::robotics::workcell::DeviceKind::ExternalAxis, &newExternalAxis },
        { vn::String(u8"positioner"), vn::robotics::workcell::DeviceKind::Positioner, &newPositioner },
        { vn::String(u8"scanner"), vn::robotics::workcell::DeviceKind::Scanner, &newScanner },
    };
    return kinds;
}

const DeviceKindInfo* findDeviceKind(const vn::String& id)
{
    for (const DeviceKindInfo& row : deviceKinds()) {
        if (row.id == id) {
            return &row;
        }
    }
    return nullptr;
}

} // namespace robotstudio::kit
