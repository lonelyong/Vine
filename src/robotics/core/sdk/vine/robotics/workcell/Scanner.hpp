#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <cmath>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/math/Matrix3x3.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "Device.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

struct ScannerData;

/**
 * @brief A measurement device: a rig of cameras, projectors and the one measurement volume they see.
 *
 * @details
 * - The shape follows the reference tool's scanner: a PART TREE of optical elements, not a flat bag of parameters.
 *   `OpticalDevice` is the one thing every part has (a mount frame), `OpticalEmitter` marks a part that projects light,
 *   `PinholeDevice` adds a pinhole model (resolution, clip planes, design and calibrated intrinsics), and `Camera`,
 *   `Projector` and `LaserEmitter` are the parts themselves. A projector is therefore a pinhole device AND an emitter,
 *   which is what lets a consumer ask "the pinhole parts" without caring whether it holds a camera or a projector
 *   (`G1`, `G12`).
 * - A PART OWNS NO FRAME: it names one by `frame_name` and borrows it once the device's frame tree exists, so a camera
 *   mounted on a joint follows the joint with no second pose to keep in step (`G13`, `G14`). The design pose is the
 *   frame's own fixed transform; a calibrated pose is a frame property, not a camera property.
 * - THE MEASUREMENT VOLUME IS ONE PARAMETER SET: three view planes (near, best, far), each a rectangle at a distance,
 *   with the field of view DERIVED from that rectangle rather than stored beside it. The reference model deleted its
 *   per-projector field of view, depth of field and measuring distance when it grew this structure, and this tree makes
 *   the same decision: one volume describes what is measured, a projector describes how light is thrown (`G1`).
 * - DEFINITIONS LIVE IN `ScannerData`, and every accessor answers from there: the scanner keeps views of the parts,
 *   never a copy of them (`G14`).
 *
 * A scanner is configured with `init(std::unique_ptr<DeviceData>)` exactly like any other device; the definition data
 * must be (or wrap) a `ScannerData`. Frames are bound by name after the base device has built its frame tree.
 */
class VN_ROBOTICS_CORE_API Scanner : public Device {
  public:
    /**
     * @brief Pinhole camera intrinsics (pixels).
     *
     * @details
     * - The four numbers of the pinhole model and nothing else: resolution and clip planes belong to the part that
     *   carries them (`PinholeDevice`), so a calibration replaces these and leaves the geometry alone (`G14`).
     */
    struct VN_ROBOTICS_CORE_API PinholeIntrinsics {
        /// Focal length on x, in px.
        double focal_x{ 0.0 };
        /// Focal length on y, in px.
        double focal_y{ 0.0 };
        /// Principal point on x, in px.
        double center_x{ 0.0 };
        /// Principal point on y, in px.
        double center_y{ 0.0 };

        /**
         * @brief Builds the 3x3 pinhole matrix K.
         *
         * @return `[[fx, 0, cx], [0, fy, cy], [0, 0, 1]]`.
         */
        [[nodiscard]] math::Mat3d toK() const noexcept
        {
            return math::Mat3d(focal_x, 0.0, center_x, 0.0, focal_y, center_y, 0.0, 0.0, 1.0);
        }
    };

    /**
     * @brief What every optical part has: a mount frame in this device's frame tree.
     *
     * @details
     * - The frame is named while the definition is read and borrowed once the device is built; a part never owns a
     *   coordinate system of its own (`G13`).
     * - `frame` is null until the name is bound, and stays null when the name names no frame of this device.
     */
    struct VN_ROBOTICS_CORE_API OpticalDevice {
        /// Name of the frame this part is mounted on; kept while parsing, `frame` is non-null once bound.
        String frame_name;
        /// Borrowed: the part's frame in this device's frame tree.
        raw_ptr<kinematics::Frame> frame{};

        /**
         * @brief Returns the design pose, relative to the frame's parent.
         *
         * @return The frame's fixed transform, identity when no frame is bound.
         */
        [[nodiscard]] math::Isometry3d designTransform() const noexcept
        {
            return frame != nullptr ? frame->fixedTransform() : math::Isometry3d{};
        }
    };

    /**
     * @brief The part that throws the light: a projector or a laser.
     *
     * @note An optical device with no pinhole model of its own; a projector also carries one (`Projector`).
     */
    struct VN_ROBOTICS_CORE_API OpticalEmitter : virtual OpticalDevice {
    };

    /**
     * @brief An optical part with a pinhole model: a camera or a projector.
     *
     * @details
     * - RESOLUTION AND CLIP PLANES ARE SHARED BY THE PART, not by a calibration: a recalibration keeps them.
     * - `design_intrinsics` is what the definition states; `calibrated_intrinsics` is what a calibration produced. The
     *   two are separate fields so a consumer can show the difference instead of overwriting the design (`G4`).
     * - The field of view is DERIVED from the intrinsics and the resolution, never stored: a stored angle beside the
     *   numbers it comes from is a second truth that drifts (`G1`).
     */
    struct VN_ROBOTICS_CORE_API PinholeDevice : virtual OpticalDevice {
        /// Image width, in px.
        int width{ 0 };
        /// Image height, in px.
        int height{ 0 };
        /// Near clip plane, in the model's length unit (millimetres in memory).
        double near_plane{ 0.0 };
        /// Far clip plane, in the model's length unit (millimetres in memory).
        double far_plane{ 0.0 };

        /// Intrinsics the definition states (the design values).
        PinholeIntrinsics design_intrinsics;
        /// Intrinsics a calibration produced.
        PinholeIntrinsics calibrated_intrinsics;

        /**
         * @brief Returns the intrinsics a field of view is computed from.
         *
         * @details
         * - The calibrated values answer when they carry a focal length on both axes; otherwise the design values do,
         *   so a camera that was never calibrated still reports what it sees instead of a zero angle (`G4`).
         *
         * @return The intrinsics to derive from; the design ones when the calibrated ones have no focal length.
         */
        [[nodiscard]] const PinholeIntrinsics& effectiveIntrinsics() const noexcept
        {
            if (calibrated_intrinsics.focal_x > 0.0 && calibrated_intrinsics.focal_y > 0.0) {
                return calibrated_intrinsics;
            }
            return design_intrinsics;
        }

        /**
         * @brief Returns the horizontal field of view, in rad.
         *
         * @details
         * - The principal point is honoured: when it lies inside the image the angle is the sum of the two halves, so
         *   an off-centre calibration reports what it really sees. When it is uncalibrated (zero, or outside the
         *   image) the angle falls back to the symmetric one computed from the image centre.
         *
         * @return The horizontal angle; 0 when the resolution or the focal length is not usable.
         */
        [[nodiscard]] double fovH() const noexcept
        {
            const PinholeIntrinsics& intrinsics = effectiveIntrinsics();
            if (width <= 0 || intrinsics.focal_x <= 0.0) {
                return 0.0;
            }
            const double center = intrinsics.center_x;
            if (center > 0.0 && center < static_cast<double>(width)) {
                return std::atan(center / intrinsics.focal_x) +
                       std::atan((static_cast<double>(width) - center) / intrinsics.focal_x);
            }
            return 2.0 * std::atan(static_cast<double>(width) / (2.0 * intrinsics.focal_x));
        }

        /**
         * @brief Returns the vertical field of view, in rad.
         *
         * @note Same rule as `fovH()`, on the vertical axis.
         *
         * @return The vertical angle; 0 when the resolution or the focal length is not usable.
         */
        [[nodiscard]] double fovV() const noexcept
        {
            const PinholeIntrinsics& intrinsics = effectiveIntrinsics();
            if (height <= 0 || intrinsics.focal_y <= 0.0) {
                return 0.0;
            }
            const double center = intrinsics.center_y;
            if (center > 0.0 && center < static_cast<double>(height)) {
                return std::atan(center / intrinsics.focal_y) +
                       std::atan((static_cast<double>(height) - center) / intrinsics.focal_y);
            }
            return 2.0 * std::atan(static_cast<double>(height) / (2.0 * intrinsics.focal_y));
        }
    };

    /**
     * @brief A camera: a pinhole device that captures.
     */
    struct VN_ROBOTICS_CORE_API Camera : PinholeDevice {
    };

    /**
     * @brief A projector: a pinhole device that also emits.
     */
    struct VN_ROBOTICS_CORE_API Projector : PinholeDevice, OpticalEmitter {
    };

    /**
     * @brief A laser emitter: an optical device that emits and carries no pinhole model.
     *
     * @note The reference model defines the type and carries no container for it, and this tree does the same: a
     *       scanner definition holds cameras and projectors today, and a laser row joins the file format when a
     *       consumer needs one.
     */
    struct VN_ROBOTICS_CORE_API LaserEmitter : OpticalEmitter {
    };

    /**
     * @brief The measurement volume: one origin frame and three view planes.
     *
     * @details
     * - The volume is a property of the MEASUREMENT, not of a projector: any number of optical parts may look at it,
     *   and the scanner is configured once for what it measures (`G1`, `G14`).
     * - A plane is a rectangle at a distance; its field of view is derived from the rectangle (`ViewPlane::fovH()`),
     *   the same relation a pinhole device derives from its intrinsics.
     * - `origin_frame` aligns the volume with a frame of the device: a scanner mounted on a joint measures relative to
     *   that joint once the name is bound.
     */
    struct VN_ROBOTICS_CORE_API MeasurementParameters {
        /// Name of the frame the volume is aligned to; kept while parsing, `origin_frame` is non-null once bound.
        String origin_frame_name;
        /// Borrowed: the frame the volume is aligned to.
        raw_ptr<kinematics::Frame> origin_frame{};

        /**
         * @brief One view plane: a rectangle centred on the optical axis at a distance.
         */
        struct ViewPlane {
            /// Rectangle width, in the model's length unit (millimetres in memory).
            double width{ 0.0 };
            /// Rectangle height, in the model's length unit (millimetres in memory).
            double height{ 0.0 };
            /// Distance from the origin, in the model's length unit (millimetres in memory).
            double distance{ 0.0 };

            /**
             * @brief Returns the horizontal field of view this plane subtends, in rad.
             *
             * @return The angle; 0 when the width or the distance is not usable.
             */
            [[nodiscard]] double fovH() const noexcept
            {
                return distance > 0.0 && width > 0.0 ? 2.0 * std::atan(width / (2.0 * distance)) : 0.0;
            }

            /**
             * @brief Returns the vertical field of view this plane subtends, in rad.
             *
             * @return The angle; 0 when the height or the distance is not usable.
             */
            [[nodiscard]] double fovV() const noexcept
            {
                return distance > 0.0 && height > 0.0 ? 2.0 * std::atan(height / (2.0 * distance)) : 0.0;
            }
        };

        /// Nearest usable plane.
        ViewPlane near_plane;
        /// The plane the measurement is designed around (the reference tool's "best" plane).
        ViewPlane best_plane;
        /// Farthest usable plane.
        ViewPlane far_plane;
    };

  public:
    /**
     * @brief Constructs an empty scanner; configure it with init().
     */
    Scanner();

    /**
     * @brief Constructs a scanner with the given name.
     *
     * @param name The device name.
     */
    explicit Scanner(const String& name);

    /**
     * @brief Destroys the scanner.
     */
    ~Scanner() override;

  public:
    /**
     * @brief Configures the scanner from definition data (takes ownership).
     *
     * Builds the base device, then rebuilds the camera/projector views and
     * binds their frames by name.
     *
     * @param data The device definition data (must be or wrap a ScannerData).
     */
    void init(std::unique_ptr<DeviceData> data) override;

    /**
     * @brief Returns the cameras (non-owning views into the definition data).
     *
     * @return The cameras.
     */
    const std::vector<raw_ptr<Camera>>& cameras() const
    {
        return cameras_;
    }

    /**
     * @brief Returns the cameras as a mutable view.
     *
     * Camera contents may be edited, but cameras cannot be added/removed here.
     *
     * @return The cameras.
     */
    std::vector<raw_ptr<Camera>>& cameras()
    {
        return cameras_;
    }

    /**
     * @brief Returns the projectors (non-owning views into the definition data).
     *
     * @return The projectors.
     */
    const std::vector<raw_ptr<Projector>>& projectors() const
    {
        return projectors_;
    }

    /**
     * @brief Returns the projectors as a mutable view.
     *
     * Projector contents may be edited, but projectors cannot be added/removed
     * here.
     *
     * @return The projectors.
     */
    std::vector<raw_ptr<Projector>>& projectors()
    {
        return projectors_;
    }

    /**
     * @brief Returns the measurement volume this scanner is configured for.
     *
     * @return The parameters; the reference is the definition data's own value, so an empty scanner answers zeros.
     */
    [[nodiscard]] const MeasurementParameters& measurementParameters() const;

    /**
     * @brief Replaces the measurement volume.
     *
     * @details
     * - The values are stored in the definition data, which is what `measurementParameters()` reads back: one truth.
     * - The origin frame is bound from `origin_frame_name` against this device's frames when that name is not empty, so
     *   a caller may pass names only; a non-empty name that resolves to no frame leaves `origin_frame` null.
     *
     * @param parameters The new volume.
     */
    void setMeasurementParameters(const MeasurementParameters& parameters);

  protected:
    /**
     * @brief Casts/wraps definition data into ScannerData.
     *
     * @param data The definition data.
     * @return The scanner definition data.
     */
    static std::unique_ptr<ScannerData> asScannerData(std::unique_ptr<DeviceData> data);

    /**
     * @brief Builds the base device, rebuilds the part views and binds every frame by name.
     *
     * @param data The scanner definition data.
     */
    void initScanner(std::unique_ptr<ScannerData> data);

    /**
     * @brief Returns the definition data as this scanner's definition.
     *
     * @return The same object `data()` answers, or null when the scanner is not initialized.
     */
    [[nodiscard]] ScannerData* scannerData() const;

    /**
     * @brief Binds the measurement volume's origin frame from its name.
     */
    void bindMeasurementOrigin();

  private:
    std::vector<raw_ptr<Camera>>    cameras_;
    std::vector<raw_ptr<Projector>> projectors_;
};

/**
 * @brief Scanner definition data (immutable): extends DeviceData.
 *
 * @details
 * - Adds unique ownership of the cameras and projectors, and the one measurement volume. Parts are owned here and only
 *   referenced elsewhere; `frame` pointers are empty in a clone and rebound by name when a device is built (`G13`).
 */
struct VN_ROBOTICS_CORE_API ScannerData : DeviceData {
    /// Cameras, owned.
    std::vector<std::unique_ptr<Scanner::Camera>> cameras;
    /// Projectors, owned.
    std::vector<std::unique_ptr<Scanner::Projector>> projectors;
    /// The measurement volume, with its origin frame bound by name.
    Scanner::MeasurementParameters measurement_parameters;

    /**
     * @brief Creates a deep copy as a ScannerData.
     *
     * @details
     * - Cameras, projectors and the measurement volume are copied by value; every `frame` pointer is cleared and is
     *   rebound by name when a device is built from the clone.
     *
     * @return The cloned definition data.
     */
    std::unique_ptr<DeviceData> clone() const override;
};

VN_ROBOTICS_WORKCELL_NS_END
