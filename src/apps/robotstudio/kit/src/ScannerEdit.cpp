#include <robotstudio/kit/ScannerEdit.hpp>

#include <algorithm>
#include <array>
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

/// The clone every definition edit works on and the refusal they all answer (`DefinitionDraft.hpp`): the
/// device-structure and the scanner verbs share one pair (`G1`, `G10`).
using detail::Draft;
using detail::refuse;

/// The tolerance two pinhole numbers or two plane lengths are compared at: the model's own 1e-6 (`2.37`).
constexpr double kNumberTolerance = 1e-6;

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
 * @brief The definition's data as a scanner's, or null when it is not one.
 *
 * @details
 * - `isScanner()` and every read answer from this one cast, so "is this a scanner" has one spelling (`G1`).
 *
 * @param device The definition; borrowed.
 * @return The data, or null for a definition that is not (or does not wrap) a `ScannerData`.
 */
const vn::robotics::workcell::ScannerData* scannerData(const vn::robotics::workcell::Device& device)
{
    return dynamic_cast<const vn::robotics::workcell::ScannerData*>(device.data());
}

/**
 * @brief The draft's definition data as a scanner's.
 *
 * @details
 * - NO NULL ANSWER: the verb accepted this same definition through `isScanner()` before opening the draft, and a draft
 *   is a clone of it (`ScannerData::clone()`), so the clone's data is a `ScannerData` too. A second test would be a
 *   branch for a state the contract rules out, and its refusal would report a case the code cannot reach (`G4`, `G1`).
 *
 * @param draft The edit's draft, whose definition `isScanner()` accepted.
 * @return The definition data as scanner data.
 */
vn::robotics::workcell::ScannerData& scannerDataOf(Draft& draft)
{
    return static_cast<vn::robotics::workcell::ScannerData&>(draft.data());
}

/**
 * @brief The link one optical edit names, or the sentence that refuses it.
 *
 * @details
 * - Both verbs that write a part open the same way: the definition must be a scanner, the name must resolve to a link,
 *   the link must hang on a named joint (a part names its frame by name, `N25`), and the base link can carry no part
 *   (`2.46`). Answering those four questions once is what keeps the two verbs' refusals from drifting apart (`G1`,
 *   `G6`).
 */
struct OpticalTarget {
    /// The link the edit names; null when `refusal` is set.
    const vn::robotics::workcell::Link* link{ nullptr };
    /// The joint that carries it and names the frame a part would use; null when `refusal` is set.
    const vn::robotics::workcell::Joint* joint{ nullptr };
    /// The sentence to answer with; empty when the pair is usable.
    vn::String refusal;
};

/**
 * @brief Resolves the link an optical edit names, or states why it cannot carry a part.
 *
 * @param device    The definition being edited; borrowed.
 * @param link_name The link the edit names.
 * @return The link and its carrier, or the sentence that refuses the edit.
 */
OpticalTarget opticalTarget(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    if (scannerData(device) == nullptr) {
        return { nullptr, nullptr, vn::String(u8"this definition is not a scanner") };
    }
    const CarriedLink carried = carriedLink(device, link_name);
    if (carried.link == nullptr) {
        return { nullptr, nullptr, vn::String(u8"no link named '") + link_name + vn::String(u8"' exists") };
    }
    if (carried.joint == nullptr) {
        return { nullptr, nullptr,
                 vn::String(u8"the base link carries no joint, so it cannot carry an optical part") };
    }
    if (carried.joint->name().empty()) {
        return { nullptr, nullptr,
                 vn::String(u8"the joint that carries '") + link_name +
                   vn::String(u8"' has no name, so a part cannot name its frame") };
    }
    return { carried.link, carried.joint, {} };
}

/**
 * @brief The pinhole part one frame names, and the role it gives the link that hangs on it.
 *
 * @details
 * - A part IS the role (`2.46`), so one walk answers both questions a surface asks about a link: which part is
 *   mounted on its frame, and therefore whether that link is a camera or a projector (`G1`).
 *
 * @tparam Data `ScannerData`, const or not; `part` is const exactly when the data is.
 */
template <typename Data>
struct OpticalPart {
    /// The part naming the frame; null when the frame carries none.
    std::conditional_t<std::is_const_v<Data>, const vn::robotics::workcell::Scanner::PinholeDevice*,
                       vn::robotics::workcell::Scanner::PinholeDevice*>
      part{ nullptr };
    /// The role the part gives its link; `None` when `part` is null.
    LinkRole role{ LinkRole::None };
};

/**
 * @brief Finds the camera or projector that names one frame (a frame carries at most one part).
 *
 * @tparam Data `ScannerData`, const or not; the answer is const exactly when the input is.
 *
 * @param data       The definition data.
 * @param frame_name The frame the part must name.
 * @return The part and its role; both empty when no part names that frame.
 */
template <typename Data>
OpticalPart<Data> opticalPart(Data& data, const vn::String& frame_name)
{
    for (const auto& camera : data.cameras) {
        if (camera != nullptr && camera->frame_name == frame_name) {
            return { camera.get(), LinkRole::Camera };
        }
    }
    for (const auto& projector : data.projectors) {
        if (projector != nullptr && projector->frame_name == frame_name) {
            return { projector.get(), LinkRole::Projector };
        }
    }
    return {};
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
 * @brief Removes every part of one container that names a frame.
 *
 * @details
 * - A role is the part that names the frame (`2.46`), so clearing or switching it removes from BOTH containers: one
 *   walk per container, spelled once instead of once per verb (`G1`).
 *
 * @tparam Parts The owning part list: `ScannerData::cameras` or `ScannerData::projectors`.
 *
 * @param parts      The container to remove from.
 * @param frame_name The frame the removed parts name.
 */
template <typename Parts>
void erasePartAt(Parts& parts, const vn::String& frame_name)
{
    parts.erase(std::remove_if(parts.begin(), parts.end(),
                               [&frame_name](const auto& part) {
                                   return part != nullptr && part->frame_name == frame_name;
                               }),
                parts.end());
}

/**
 * @brief Copies the pinhole numbers one part states onto another.
 *
 * @details
 * - Only the NUMBERS move: the frame is the caller's to state, because the part that receives them names the same
 *   frame the part that gave them did (`G13`).
 *
 * @param from The part whose numbers are read.
 * @param to   The part that receives them.
 */
void adoptNumbers(const vn::robotics::workcell::Scanner::PinholeDevice& from,
                  vn::robotics::workcell::Scanner::PinholeDevice&       to)
{
    to.width                 = from.width;
    to.height                = from.height;
    to.near_plane            = from.near_plane;
    to.far_plane             = from.far_plane;
    to.design_intrinsics     = from.design_intrinsics;
    to.calibrated_intrinsics = from.calibrated_intrinsics;
}

/**
 * @brief The volume's three planes in the order every surface states them: near, best, far.
 *
 * @details
 * - A volume writes its planes in a fixed order and compares them one against the other, so the order is stated once
 *   here instead of once per caller (`G1`).
 *
 * @tparam Parameters `MeasurementParameters`, const or not; the pointers are const exactly when they must be.
 *
 * @param parameters The volume to read the planes from.
 * @return The near, best and far plane, in that order.
 */
template <typename Parameters>
auto planesOf(Parameters& parameters)
{
    return std::array{ &parameters.near_plane, &parameters.best_plane, &parameters.far_plane };
}

/**
 * @brief Whether every number of every plane of one volume is finite.
 *
 * @param parameters The volume to check.
 * @return true when the three planes are finite.
 */
bool isFiniteVolume(const vn::robotics::workcell::Scanner::MeasurementParameters& parameters)
{
    for (const auto* plane : planesOf(parameters)) {
        if (!isFinitePlane(*plane)) {
            return false;
        }
    }
    return true;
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
    if (!(stored.origin_frame_name == asked.origin_frame_name)) {
        return false;
    }
    const auto stored_planes = planesOf(stored);
    const auto asked_planes  = planesOf(asked);
    for (std::size_t index = 0; index < stored_planes.size(); ++index) {
        if (!statesSamePlane(*stored_planes[index], *asked_planes[index])) {
            return false;
        }
    }
    return true;
}

/**
 * @brief The numbers a pinhole part states, as the kit's spec.
 *
 * @param part The stored part.
 * @return The resolution, both clip planes and the design intrinsics.
 */
PinholeSpec specOf(const vn::robotics::workcell::Scanner::PinholeDevice& part)
{
    return PinholeSpec{
        .width             = part.width,
        .height            = part.height,
        .near_plane        = part.near_plane,
        .far_plane         = part.far_plane,
        .design_intrinsics = part.design_intrinsics,
    };
}

} // namespace

LinkOptics linkOptics(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    const auto* const data    = scannerData(device);
    const CarriedLink carried = carriedLink(device, link_name);
    // The base link names no frame a part could carry: it hangs on the device's own base frame (`2.46`).
    if (data == nullptr || carried.joint == nullptr || carried.joint->name().empty()) {
        return {};
    }

    const auto found = opticalPart(*data, carried.joint->name());
    if (found.part == nullptr) {
        return {};
    }
    return { found.role, specOf(*found.part) };
}

bool isScanner(const vn::robotics::workcell::Device& device)
{
    return scannerData(device) != nullptr;
}

LinkRole linkRole(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    return linkOptics(device, link_name).role;
}

DefinitionEditResult setLinkRole(const vn::robotics::workcell::Device& device, const vn::String& link_name, LinkRole role)
{
    OpticalTarget target = opticalTarget(device, link_name);
    if (!target.refusal.empty()) {
        return refuse(std::move(target.refusal));
    }

    Draft draft(device);
    vn::robotics::workcell::ScannerData& data = scannerDataOf(draft);

    const vn::String& frame_name = target.joint->name();
    // The part the frame carries today: its role says whether the edit is a no-op, and its numbers are what a switch
    // of kind carries over (`2.46`). Read before the erase below invalidates the pointer.
    const auto current = opticalPart(data, frame_name);
    if (current.role == role) {
        return draft.unchanged();
    }

    // A role IS the part that names the frame, so switching clears whatever named it and installs the asked part. The
    // new part KEEPS the numbers the frame already stated: a switch corrects the KIND, not the lens, and a typed spec
    // is not recoverable once dropped (`G4`, `RS1`). A frame that carried no part starts empty, because there is no
    // number to keep.
    std::unique_ptr<vn::robotics::workcell::Scanner::Camera>    camera;
    std::unique_ptr<vn::robotics::workcell::Scanner::Projector> projector;
    if (role == LinkRole::Camera) {
        camera = std::make_unique<vn::robotics::workcell::Scanner::Camera>();
        if (current.part != nullptr) {
            adoptNumbers(*current.part, *camera);
        }
        camera->frame_name = frame_name;
    }
    else if (role == LinkRole::Projector) {
        projector = std::make_unique<vn::robotics::workcell::Scanner::Projector>();
        if (current.part != nullptr) {
            adoptNumbers(*current.part, *projector);
        }
        projector->frame_name = frame_name;
    }

    erasePartAt(data.cameras, frame_name);
    erasePartAt(data.projectors, frame_name);
    if (camera != nullptr) {
        data.cameras.push_back(std::move(camera));
    }
    else if (projector != nullptr) {
        data.projectors.push_back(std::move(projector));
    }
    return draft.take();
}

std::optional<PinholeSpec> pinholeSpec(const vn::robotics::workcell::Device& device, const vn::String& link_name)
{
    return linkOptics(device, link_name).pinhole;
}

DefinitionEditResult setPinhole(const vn::robotics::workcell::Device& device, const vn::String& link_name,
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

    OpticalTarget target = opticalTarget(device, link_name);
    if (!target.refusal.empty()) {
        return refuse(std::move(target.refusal));
    }

    Draft draft(device);
    vn::robotics::workcell::Scanner::PinholeDevice* const part =
      opticalPart(scannerDataOf(draft), target.joint->name()).part;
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
    const auto* const data = scannerData(device);
    return data != nullptr ? data->measurement_parameters : kUnset;
}

DefinitionEditResult setMeasurementParameters(const vn::robotics::workcell::Device& device,
                                        const vn::robotics::workcell::Scanner::MeasurementParameters& parameters)
{
    if (!isScanner(device)) {
        return refuse(vn::String(u8"this definition is not a scanner"));
    }
    if (!parameters.origin_frame_name.empty() && !namesAFrame(device, parameters.origin_frame_name)) {
        return refuse(vn::String(u8"no frame named '") + parameters.origin_frame_name + vn::String(u8"' exists"));
    }
    if (!isFiniteVolume(parameters)) {
        return refuse(vn::String(u8"the view plane numbers must be finite"));
    }

    Draft draft(device);
    vn::robotics::workcell::ScannerData& data = scannerDataOf(draft);
    if (statesSameVolume(data.measurement_parameters, parameters)) {
        return draft.unchanged();
    }

    data.measurement_parameters               = parameters;
    // A definition carries the NAME; the bound pointer belongs to a built device and is rebound by `init()`.
    data.measurement_parameters.origin_frame = nullptr;
    return draft.take();
}

} // namespace robotstudio::kit
