#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <map>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/math/Isometry3.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>

#include "Device.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

struct ScannerData;

/**
 * @brief A measurement device (laser scanner, camera rig, ...).
 *
 * A Scanner is a Device that carries several cameras and projectors. Cameras
 * and projectors are domain objects inside the scanner (its internal classes),
 * stored as device members like Link/Joint. They do not derive from Link or
 * Frame: they only reference an existing frame of the TF tree (frame) to query
 * poses, keeping the design pose and the calibrated pose separated on the
 * frame.
 *
 * The scanner is configured with init(std::unique_ptr<DeviceData>) exactly
 * like any other device; the definition data must be (or wrap) a ScannerData
 * carrying the cameras and projectors. Frames are bound by name after the
 * base device has built its frame tree.
 */
class VN_ROBOTICS_CORE_API Scanner : public Device {
  public:
    /**
     * @brief Camera intrinsics (value type, passed by value).
     */
    struct VN_ROBOTICS_CORE_API CameraIntrinsics {
        /// Resolution, in px.
        double width{}, height{};
        /// Principal point, in px.
        double center_x{}, center_y{};
        /// Focal length, in px.
        double focus_x{}, focus_y{};
        /// Near and far clipping plane.
        double near_{}, far_{};
    };

    /**
     * @brief Projector parameters (value type, passed by value).
     */
    struct VN_ROBOTICS_CORE_API ProjectorParams {
        /// Horizontal / vertical field of view, in rad.
        double fov_w{}, fov_h{};
        /// Measurement depth-of-field range, in mm.
        double min_dof{}, max_dof{};
        /// Measurement distance, in mm.
        double measure_dist{};
        /// Crop value.
        double crop_value{ 0.8 };
    };

    /**
     * @brief A scanner camera.
     *
     * Holds the design and calibrated intrinsics and references an existing
     * frame of the TF tree to query its pose. The design pose is the frame's
     * fixed transform relative to its parent.
     */
    struct VN_ROBOTICS_CORE_API Camera {
        CameraIntrinsics design_intrinsics;     ///< Intrinsics the device definition states.
        CameraIntrinsics calibrated_intrinsics; ///< Intrinsics after calibration.

        /// Name of the TF-tree frame (kept while parsing; `frame` is non-null once bound).
        String frame_name;
        /// Borrowed: the camera's frame in the TF tree.
        raw_ptr<kinematics::Frame> frame{};

        /**
         * @brief Returns the camera design pose (relative to its parent frame).
         *
         * @return The design fixed transform, identity when no frame is bound.
         */
        math::Isometry3d designTransform() const;
    };

    /**
     * @brief A scanner projector.
     *
     * Holds the design and calibrated parameters and references an existing
     * frame of the TF tree to query its pose.
     */
    struct VN_ROBOTICS_CORE_API Projector {
        ProjectorParams design_params;     ///< Parameters the device definition states.
        ProjectorParams calibrated_params; ///< Parameters after calibration.

        /// Name of the TF-tree frame (kept while parsing; `frame` is non-null once bound).
        String frame_name;
        /// Borrowed: the projector's frame in the TF tree.
        raw_ptr<kinematics::Frame> frame{};

        /**
         * @brief Returns the projector design pose (relative to its parent frame).
         *
         * @return The design fixed transform, identity when no frame is bound.
         */
        math::Isometry3d designTransform() const;
    };

    /**
     * @brief Miscellaneous scanner parameters (no camera/projector payload).
     */
    struct VN_ROBOTICS_CORE_API Parameters {
        std::map<String, String> values;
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
     * @brief Returns the miscellaneous scanner parameters.
     *
     * @return The parameters.
     */
    const Parameters& parameters() const
    {
        return parameters_;
    }

    /**
     * @brief Sets the miscellaneous scanner parameters.
     *
     * @param params The new parameters.
     */
    void setParameters(const Parameters& params)
    {
        parameters_ = params;
    }

  protected:
    /**
     * @brief Casts/wraps definition data into ScannerData.
     *
     * @param data The definition data.
     * @return The scanner definition data.
     */
    static std::unique_ptr<ScannerData> asScannerData(std::unique_ptr<DeviceData> data);

    /**
     * @brief Builds the base device and rebuilds camera/projector views and
     *        frame bindings.
     *
     * @param data The scanner definition data.
     */
    void initScanner(std::unique_ptr<ScannerData> data);

  private:
    std::vector<raw_ptr<Camera>>    cameras_;
    std::vector<raw_ptr<Projector>> projectors_;
    Parameters                      parameters_;
};

/**
 * @brief Scanner definition data (immutable): extends DeviceData.
 *
 * Adds unique ownership of the cameras and projectors.
 */
struct VN_ROBOTICS_CORE_API ScannerData : DeviceData {
    std::vector<std::unique_ptr<Scanner::Camera>>    cameras;
    std::vector<std::unique_ptr<Scanner::Projector>> projectors;

    /**
     * @brief Creates a deep copy as a ScannerData.
     *
     * Cameras and projectors are deep-copied and their frame bindings are
     * cleared; they are rebound by name when a device is built from the clone.
     *
     * @return The cloned definition data.
     */
    std::unique_ptr<DeviceData> clone() const override;
};

VN_ROBOTICS_WORKCELL_NS_END
