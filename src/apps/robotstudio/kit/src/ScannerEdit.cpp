#include <robotstudio/kit/ScannerEdit.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>
#include <utility>

#include <vine/String.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/workcell/Joint.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/Scanner.hpp>
#include <robotstudio/kit/Chain.hpp>

#include "DefinitionDraft.hpp"

namespace robotstudio::kit
{

namespace
{

/// The clone every definition edit works on (`DefinitionDraft.hpp`): the device-structure and the scanner verbs
/// share one draft (`G1`, `G10`).
using detail::Draft;

/// The tolerance two pinhole numbers or two plane lengths are compared at: the model's own 1e-6 (`2.37`).
constexpr double kNumberTolerance = 1e-6;

/**
 * @brief Answers a refused edit with its sentence.
 *
 * @param reason The complete sentence to show.
 * @return A result carrying no definition.
 */
DefinitionEdit refuse(vn::String reason)
{
    return { nullptr, false, std::move(reason) };
}

/**
 * @brief The link one role edit names, and the joint that carries it.
 *
 * @details
 * - A link with no carrier joint is the base link, and its base frame is the device's own uncarried frame, so the
 *   pair says "this link exists but cannot take a role" (`2.46`).
 */
struct CarriedLink {
    /// The link, or null when the definition has none by that name.
    const vn::robotics::workcell::Link* link{ nullptr };
    /// The joint that carries it; null for the base link.
    const vn::robotics::workcell::Joint* joint{ nullptr };
};

/**
 * @brief Resolves one link and the joint whose frame a part would name.
 *
 * @param device    The definition to resolve against; borrowed.
 * @param link_name The link name.
 * @return The link and its carrier; `link` is null when no link has that name.
 */
CarriedLink carriedLink(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    for (const auto& link : device.links()) {
        if (link != nullptr && link->name() == link_name) {
            return { link, carrierJoint(device, *link) };
        }
    }
    return {};
}

/**
 * @brief The pinhole part one frame names, camera first (a frame carries at most one part).
 *
 * @tparam Data A `ScannerData`, const or not; the answer is const exactly when the input is.
 *
 * @param data       The definition data.
 * @param frame_name The frame the part must name.
 * @return The part, or null when no part names that frame.
 */
template <typename Data>
std::conditional_t<std::is_const_v<Data>, const vn::robotics::workcell::Scanner::PinholeDevice*,
                   vn::robotics::workcell::Scanner::PinholeDevice*>
pinholeOf(Data& data, const vn::String& frame_name)
{
    for (const auto& camera : data.cameras) {
        if (camera != nullptr && camera->frame_name == frame_name) {
            return camera.get();
        }
    }
    for (const auto& projector : data.projectors) {
        if (projector != nullptr && projector->frame_name == frame_name) {
            return projector.get();
        }
    }
    return nullptr;
}

/**
 * @brief Whether the device's frame registry contains a frame by that name.
 *
 * @param device The definition; borrowed.
 * @param name   The frame name; empty never matches.
 * @return true when the name is one of the definition's frames.
 */
bool namesAFrame(const vn::robotics::workcell::Device& device, const vn::String& name)
{
    if (name.empty()) {
        return false;
    }
    for (const auto& frame : device.frames()) {
        if (frame != nullptr && frame->name() == name) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Whether two lengths state the same value at the edit's tolerance.
 *
 * @param left  One value.
 * @param right The other value.
 * @return true when they differ by no more than the tolerance.
 */
bool sameNumber(double left, double right)
{
    return std::abs(left - right) <= kNumberTolerance;
}

/**
 * @brief Whether a part and a spec state the same numbers.
 *
 * @param part The stored part.
 * @param spec The spec the caller states.
 * @return true when the edit would change nothing.
 */
bool statesSamePinhole(const vn::robotics::workcell::Scanner::PinholeDevice& part, const PinholeSpec& spec)
{
    const auto& design = part.design_intrinsics;
    return part.width == spec.width && part.height == spec.height && sameNumber(part.near_plane, spec.near_plane) &&
           sameNumber(part.far_plane, spec.far_plane) &&
           sameNumber(design.focal_x, spec.design_intrinsics.focal_x) &&
           sameNumber(design.focal_y, spec.design_intrinsics.focal_y) &&
           sameNumber(design.center_x, spec.design_intrinsics.center_x) &&
           sameNumber(design.center_y, spec.design_intrinsics.center_y);
}

/**
 * @brief Whether every number of one view plane is finite.
 *
 * @param plane The plane to check.
 * @return true when the width, the height and the distance are all finite.
 */
bool isFinitePlane(const vn::robotics::workcell::Scanner::MeasurementParameters::ViewPlane& plane)
{
    return std::isfinite(plane.width) && std::isfinite(plane.height) && std::isfinite(plane.distance);
}

/**
 * @brief Whether two view planes state the same rectangle at the edit's tolerance.
 *
 * @param left  One plane.
 * @param right The other plane.
 * @return true when the edit would change nothing.
 */
bool statesSamePlane(const vn::robotics::workcell::Scanner::MeasurementParameters::ViewPlane& left,
                     const vn::robotics::workcell::Scanner::MeasurementParameters::ViewPlane& right)
{
    return sameNumber(left.width, right.width) && sameNumber(left.height, right.height) &&
           sameNumber(left.distance, right.distance);
}

/**
 * @brief Whether a volume and the caller's value state the same measurement.
 *
 * @param stored The definition's volume.
 * @param asked  The value the caller states; its bound frame pointer is not compared.
 * @return true when the edit would change nothing.
 */
bool statesSameVolume(const vn::robotics::workcell::Scanner::MeasurementParameters& stored,
                      const vn::robotics::workcell::Scanner::MeasurementParameters& asked)
{
    return stored.origin_frame_name == asked.origin_frame_name && statesSamePlane(stored.near_plane, asked.near_plane) &&
           statesSamePlane(stored.best_plane, asked.best_plane) && statesSamePlane(stored.far_plane, asked.far_plane);
}

} // namespace

bool isScanner(const vn::robotics::workcell::Device& device)
{
    return dynamic_cast<const vn::robotics::workcell::ScannerData*>(device.data()) != nullptr;
}

LinkRole linkRole(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    const auto* const data = dynamic_cast<const vn::robotics::workcell::ScannerData*>(device.data());
    if (data == nullptr) {
        return LinkRole::None;
    }
    const CarriedLink carried = carriedLink(device, link_name);
    // The base link names no frame a part could carry: it hangs on the device's own base frame (`2.46`).
    if (carried.link == nullptr || carried.joint == nullptr || carried.joint->name().empty()) {
        return LinkRole::None;
    }

    const vn::String& frame_name = carried.joint->name();
    for (const auto& camera : data->cameras) {
        if (camera != nullptr && camera->frame_name == frame_name) {
            return LinkRole::Camera;
        }
    }
    for (const auto& projector : data->projectors) {
        if (projector != nullptr && projector->frame_name == frame_name) {
            return LinkRole::Projector;
        }
    }
    return LinkRole::None;
}

DefinitionEdit setLinkRole(const vn::robotics::workcell::Device& device, const vn::String& link_name, LinkRole role)
{
    if (!isScanner(device)) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }
    const CarriedLink carried = carriedLink(device, link_name);
    if (carried.link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }
    if (carried.joint == nullptr) {
        return refuse(vn::String(u8"the base link carries no joint, so it cannot take an optical role"));
    }
    if (carried.joint->name().empty()) {
        return refuse(vn::String(u8"the joint that carries '") + link_name +
                      vn::String(u8"' has no name, so a part cannot name its frame"));
    }

    Draft draft(device);
    auto* const data = dynamic_cast<vn::robotics::workcell::ScannerData*>(&draft.data());
    if (data == nullptr) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }

    const vn::String& frame_name = carried.joint->name();
    const LinkRole    previous   = linkRole(device, link_name);
    if (previous == role) {
        return draft.unchanged();
    }

    // A role IS the part that names the frame, so switching clears whatever named it and installs the asked part.
    data->cameras.erase(std::remove_if(data->cameras.begin(), data->cameras.end(),
                                       [&frame_name](const auto& camera) {
                                           return camera != nullptr && camera->frame_name == frame_name;
                                       }),
                        data->cameras.end());
    data->projectors.erase(std::remove_if(data->projectors.begin(), data->projectors.end(),
                                          [&frame_name](const auto& projector) {
                                              return projector != nullptr && projector->frame_name == frame_name;
                                          }),
                           data->projectors.end());

    if (role == LinkRole::Camera) {
        auto camera         = std::make_unique<vn::robotics::workcell::Scanner::Camera>();
        camera->frame_name = frame_name;
        data->cameras.push_back(std::move(camera));
    }
    else if (role == LinkRole::Projector) {
        auto projector         = std::make_unique<vn::robotics::workcell::Scanner::Projector>();
        projector->frame_name = frame_name;
        data->projectors.push_back(std::move(projector));
    }
    return draft.take();
}

std::optional<PinholeSpec> pinholeSpec(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    const auto* const data = dynamic_cast<const vn::robotics::workcell::ScannerData*>(device.data());
    const CarriedLink carried = carriedLink(device, link_name);
    if (data == nullptr || carried.joint == nullptr) {
        return std::nullopt;
    }

    const auto* const part = pinholeOf(*data, carried.joint->name());
    if (part == nullptr) {
        return std::nullopt;
    }
    return PinholeSpec{
        .width             = part->width,
        .height            = part->height,
        .near_plane        = part->near_plane,
        .far_plane         = part->far_plane,
        .design_intrinsics = part->design_intrinsics,
    };
}

DefinitionEdit setPinhole(const vn::robotics::workcell::Device& device, const vn::String& link_name,
                          const PinholeSpec& spec)
{
    if (spec.width < 0 || spec.height < 0) {
        return refuse(vn::String(u8"the resolution cannot be negative"));
    }
    const auto* const intrinsics = &spec.design_intrinsics;
    if (!std::isfinite(spec.near_plane) || !std::isfinite(spec.far_plane) || !std::isfinite(intrinsics->focal_x) ||
        !std::isfinite(intrinsics->focal_y) || !std::isfinite(intrinsics->center_x) ||
        !std::isfinite(intrinsics->center_y)) {
        return refuse(vn::String(u8"the pinhole numbers must be finite"));
    }

    if (!isScanner(device)) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }
    const CarriedLink carried = carriedLink(device, link_name);
    if (carried.link == nullptr) {
        return refuse(vn::String(u8"no link named '") + link_name + vn::String(u8"' exists"));
    }
    if (carried.joint == nullptr) {
        return refuse(vn::String(u8"the base link carries no camera and no projector"));
    }

    Draft draft(device);
    auto* const data = dynamic_cast<vn::robotics::workcell::ScannerData*>(&draft.data());
    vn::robotics::workcell::Scanner::PinholeDevice* const part =
      data != nullptr ? pinholeOf(*data, carried.joint->name()) : nullptr;
    if (part == nullptr) {
        return refuse(vn::String(u8"the link '") + link_name + vn::String(u8"' carries no camera and no projector"));
    }
    if (statesSamePinhole(*part, spec)) {
        return draft.unchanged();
    }

    part->width             = spec.width;
    part->height            = spec.height;
    part->near_plane        = spec.near_plane;
    part->far_plane         = spec.far_plane;
    part->design_intrinsics = spec.design_intrinsics;
    // One editor states design values only, so the calibration follows the design instead of keeping stale numbers
    // that would answer `effectiveIntrinsics()` with a field of view nobody typed (`N25`).
    part->calibrated_intrinsics = spec.design_intrinsics;
    return draft.take();
}

const vn::robotics::workcell::Scanner::MeasurementParameters&
measurementParameters(const vn::robotics::workcell::Device& device)
{
    static const vn::robotics::workcell::Scanner::MeasurementParameters kUnset;
    const auto* const data = dynamic_cast<const vn::robotics::workcell::ScannerData*>(device.data());
    return data != nullptr ? data->measurement_parameters : kUnset;
}

DefinitionEdit setMeasurementParameters(const vn::robotics::workcell::Device& device,
                                        const vn::robotics::workcell::Scanner::MeasurementParameters& parameters)
{
    if (!isScanner(device)) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }
    if (!parameters.origin_frame_name.empty() && !namesAFrame(device, parameters.origin_frame_name)) {
        return refuse(vn::String(u8"no frame named '") + parameters.origin_frame_name + vn::String(u8"' exists"));
    }
    if (!isFinitePlane(parameters.near_plane) || !isFinitePlane(parameters.best_plane) ||
        !isFinitePlane(parameters.far_plane)) {
        return refuse(vn::String(u8"the view plane numbers must be finite"));
    }

    Draft draft(device);
    auto* const data = dynamic_cast<vn::robotics::workcell::ScannerData*>(&draft.data());
    if (data == nullptr) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }
    if (statesSameVolume(data->measurement_parameters, parameters)) {
        return draft.unchanged();
    }

    data->measurement_parameters               = parameters;
    // A definition carries the NAME; the bound pointer belongs to a built device and is rebound by `init()`.
    data->measurement_parameters.origin_frame = nullptr;
    return draft.take();
}

} // namespace robotstudio::kit
