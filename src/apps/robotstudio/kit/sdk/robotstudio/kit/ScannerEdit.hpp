#pragma once

#include "kit_global.hpp"

#include <cstdint>
#include <optional>

#include <vine/String.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Scanner.hpp>

#include "DeviceEdit.hpp"

/**
 * @brief The scanner's definition edits: what a link IS optically, what it sees, and the volume measured.
 *
 * @details
 * - THE ROLE IS DERIVED, NEVER STORED: the model carries cameras and projectors as its own parts of `ScannerData`,
 *   and a part names the frame it hangs from. A link's base frame IS the carrier joint's frame (`FramedObject`), so
 *   the role of a link is "the part whose `frame_name` is the joint that carries it" - the reference builder's own
 *   rule, and the reason no link grows a field the file format does not have (`G1`, `G13`).
 * - THE BASE LINK TAKES NO ROLE: it hangs on the device's own base frame, which is not one of the frames a part can
 *   name, so both the read and the write answer `None`/a refusal instead of inventing a name for it (`G4`).
 * - EVERY EDIT IS THE SAME CLONE-AND-INSTALL as `DeviceEdit.hpp`: the live definition is never mutated, and a refusal
 *   leaves the device untouched (`G10`, `G11`). A device whose definition is not a `ScannerData` refuses every verb
 *   here, because a part has nowhere to live.
 */
namespace robotstudio::kit
{

/**
 * @brief What one link of a scanner definition is: an ordinary mount, a camera or a projector.
 *
 * @details
 * - The underlying type is part of the layout: the value travels through the `sdk/` surface a panel reads.
 * - `None` is the stored "no optical part", not a third kind of part: clearing a role removes the part the link
 *   carried, which is exactly what the file stores (no entry).
 */
enum class LinkRole : std::uint8_t
{
    /// An ordinary link: no camera and no projector names its frame.
    None = 0,
    /// The link carries a camera.
    Camera,
    /// The link carries a projector.
    Projector,
};

/**
 * @brief The numbers one pinhole part states: its resolution, clip planes and design intrinsics.
 *
 * @details
 * - RESOLUTION AND CLIP PLANES BELONG TO THE PART, NOT TO A CALIBRATION (`PinholeDevice`), so one spec carries them
 *   together with the design intrinsics a user types.
 * - `design_intrinsics` is what the definition states; the calibrated intrinsics are NOT part of this spec, because
 *   the editors Vine has hold design values only - the edit sets the calibration equal to the design, which is the
 *   reference builder's rule (`N25`).
 * - `width` / `height` are whole pixels and never negative; lengths are the model's in-memory unit (millimetres).
 */
struct ROBOTSTUDIO_KIT_API PinholeSpec {
    /// Image width, in px.
    int width{ 0 };
    /// Image height, in px.
    int height{ 0 };
    /// Near clip plane, in the model's length unit.
    double near_plane{ 0.0 };
    /// Far clip plane, in the model's length unit.
    double far_plane{ 0.0 };
    /// Intrinsics the definition states (the design values).
    vn::robotics::workcell::Scanner::PinholeIntrinsics design_intrinsics;
};

/**
 * @brief What one link of a scanner definition IS and sees with: its optical role and, when it has a part, its numbers.
 *
 * @details
 * - ONE READ, TWO FACTS: the role IS the part that names the frame (`2.46`), so a surface that shows both - the link
 *   information panel's Optics page - asks once instead of resolving the link, its carrier and its part again for every
 *   question. The page reads this on a refresh that also runs while a joint is dragged, which is the one cost that may
 *   shape a value here (`G10`).
 * - `role` and `pinhole` can never disagree: both are read from the same part in the same walk (`G1`).
 */
struct ROBOTSTUDIO_KIT_API LinkOptics {
    /// The role the link's part gives it; `None` when no camera and no projector names its frame.
    LinkRole role{ LinkRole::None };
    /// The numbers of the part that names the link's frame; empty when there is no such part.
    std::optional<PinholeSpec> pinhole;
};

/**
 * @brief Reads what one link of a scanner definition is and sees with.
 *
 * @details
 * - The base link, an unknown link and a definition that is not a scanner all answer `None` with no numbers - the same
 *   answers `linkRole()` and `pinholeSpec()` give one at a time, because they are this read projected to one half.
 *
 * @param device    The scanner definition; borrowed.
 * @param link_name The link to ask about.
 * @return The role and, when a part names the frame, its numbers.
 */
ROBOTSTUDIO_KIT_API LinkOptics linkOptics(const vn::robotics::workcell::Device& device,
                                          const vn::String& link_name);

/**
 * @brief Whether a device's definition is a scanner rig, i.e. a `ScannerData` the scanner verbs can edit.
 *
 * @details
 * - THE QUESTION IS ABOUT THE DATA, not about the device class: the parts live in `ScannerData`, and a definition
 *   whose data is a plain `DeviceData` has nowhere to keep a camera. A surface asks this instead of casting a
 *   `Device`, so "may this definition carry optical parts" has one answer (`G1`).
 *
 * @param device The device whose definition is asked; borrowed.
 * @return true when the definition is (or wraps) a `ScannerData`.
 */
ROBOTSTUDIO_KIT_API bool isScanner(const vn::robotics::workcell::Device& device);

/**
 * @brief Reads what one link of a scanner definition is.
 *
 * @details
 * - The link's carrier joint names the frame; a camera or projector whose `frame_name` is that name makes the link a
 *   camera or a projector. The base link hangs on the device base frame, which a part cannot name, so it is `None`.
 *
 * @param device    The scanner definition; borrowed.
 * @param link_name The link to ask about.
 * @return The role; `None` for the base link, an unknown link and a definition that is not a scanner.
 */
ROBOTSTUDIO_KIT_API LinkRole linkRole(const vn::robotics::workcell::Device& device, const vn::String& link_name);

/**
 * @brief Makes one link a camera or a projector, or clears its optical role.
 *
 * @details
 * - Clearing and switching are one edit because the file stores at most one part per frame: the link's existing
 *   camera or projector is removed first, and the asked role installs its own part naming the carrier joint's frame
 *   (`2.46`).
 * - SWITCHING KEEPS THE NUMBERS: a camera and a projector are both pinhole parts, so a link that becomes the other
 *   kind inherits the resolution, the clip planes and both intrinsic sets the frame already stated. A switch corrects
 *   the KIND, not the lens, and this product has no undo (`RS1`), so dropping eight typed numbers on a mis-click would
 *   be unrecoverable (`G4`).
 * - A frame that carried no part starts empty: the model's zeros are "not configured yet", and inventing a resolution
 *   or a focal length would make the definition claim a calibration nobody entered (`G4`). Clearing a role removes the
 *   part, and the numbers live on the part, so `None` has nowhere in the file to keep them.
 * - Refused: a definition that is not a scanner, an unknown link, the base link (no carrier joint to name), and a
 *   joint whose name is empty (a part identifies its frame by name, `N25`). Asking for the role the link already has
 *   answers `changed == false`.
 *
 * @param device    The scanner definition; borrowed and never modified.
 * @param link_name The link that takes the role.
 * @param role      The role to store; `None` clears it.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setLinkRole(const vn::robotics::workcell::Device& device,
                                               const vn::String& link_name, LinkRole role);

/**
 * @brief Reads the pinhole numbers of the link's camera or projector.
 *
 * @param device    The scanner definition; borrowed.
 * @param link_name The link whose part is read.
 * @return The numbers, or nothing when the link carries no camera and no projector.
 */
ROBOTSTUDIO_KIT_API std::optional<PinholeSpec> pinholeSpec(const vn::robotics::workcell::Device& device,
                                                           const vn::String& link_name);

/**
 * @brief Replaces the pinhole numbers of the link's camera or projector.
 *
 * @details
 * - The edit writes the resolution, both clip planes and the DESIGN intrinsics, and sets the calibrated intrinsics
 *   equal to them: the only editor Vine has states design values, so keeping a stale calibration beside a new design
 *   would leave the part reporting a field of view nobody typed (`G1`, `N25`).
 * - A negative resolution is refused; the lengths and intrinsics only have to be finite, because a zero or a
 *   negative plane is the model's own "not usable yet" state and the derived field of view already answers 0 for it.
 * - Re-stating every number answers `changed == false`.
 *
 * @param device    The scanner definition; borrowed and never modified.
 * @param link_name The link whose part is edited.
 * @param spec      The new numbers.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult setPinhole(const vn::robotics::workcell::Device& device,
                                              const vn::String& link_name, const PinholeSpec& spec);

/**
 * @brief Reads the measurement volume of a scanner definition.
 *
 * @details
 * - The value is the model's own `MeasurementParameters`, not a second spec: its three view planes and the origin
 *   frame name are exactly what the file stores, so a read-then-write of an unchanged volume is the same value
 *   (`G1`). `origin_frame` is the definition's borrowed binding and is not part of what an edit states.
 *
 * @param device The scanner definition; borrowed.
 * @return The volume; zeros for a definition that is not a scanner.
 */
ROBOTSTUDIO_KIT_API const vn::robotics::workcell::Scanner::MeasurementParameters&
measurementParameters(const vn::robotics::workcell::Device& device);

/**
 * @brief Replaces a scanner's measurement volume: one origin frame and three view planes.
 *
 * @details
 * - The origin frame is a FRAME NAME of this device (the joints a scanner is built from); an empty name clears the
 *   binding, and a name that resolves to no frame is refused instead of being stored and silently dropped on the next
 *   install (`G4`, `N25`). The bound pointer is cleared here and rebound by `Scanner::init()`.
 * - Re-stating every number and the same origin answers `changed == false`.
 *
 * @param device     The scanner definition; borrowed and never modified.
 * @param parameters The new volume; its `origin_frame` pointer is ignored.
 * @return The new definition, or the sentence that refused the edit.
 */
ROBOTSTUDIO_KIT_API DefinitionEditResult
setMeasurementParameters(const vn::robotics::workcell::Device& device,
                         const vn::robotics::workcell::Scanner::MeasurementParameters& parameters);

} // namespace robotstudio::kit
