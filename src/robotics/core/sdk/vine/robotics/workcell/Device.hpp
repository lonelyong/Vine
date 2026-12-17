#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/models/Material.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/raw_ptr.hpp>
#include <vine/robotics/kinematics/Frame.hpp>
#include <vine/robotics/kinematics/KinematicsBase.hpp>
#include <vine/robotics/kinematics/Q.hpp>
#include <vine/robotics/kinematics/State.hpp>

#include "Joint.hpp"
#include "Link.hpp"
#include "SceneObject.hpp"

VN_ROBOTICS_WORKCELL_NS_BEGIN

/**
 * @brief Kind of a device.
 */
enum class DeviceKind
{
    /// Robot arm.
    Manipulator = 1,
    /// External axis.
    ExternalAxis,
    /// Positioner.
    Positioner,
    /// Scanner.
    Scanner,
    /// Tool.
    Tool,
    /// Anything else.
    Other = 255
};

/**
 * @brief Length unit of a device file's coordinates.
 *
 * The value is used as a scale-factor ratio: converting a length from unit A
 * to unit B multiplies by value(B) / value(A).
 */
enum class LengthUnit
{
    /// Meter.
    Meter      = 1,
    /// Millimeter (in-memory default).
    Millimeter = 1000,
};

/**
 * @brief Device metadata (identity / product / version information).
 *
 * name is the original device name (not the instance name). Serialization
 * fields (timestamps, length unit, default IK solver) are carried here so
 * the IO layer can round-trip them.
 */
struct VN_ROBOTICS_CORE_API DeviceMetadata {
    /// Identity of the device: id, its own name, description and serial number.
    String id;
    String name; // The device's own name (not the instance name).
    String description;
    String sn;
    /// Product: manufacturer and model.
    String manufacturer;
    String model;
    /// Author of the definition.
    String author;
    /// Version of the definition.
    String version;
    /// Serialization: the timestamps, the length unit and the IK solver type travel with the file.
    String                   create_time;
    String                   modified_time;
    LengthUnit               length_unit{ LengthUnit::Millimeter };
    kinematics::IKSolverType ik_solver_type{ kinematics::IKSolverType::Iterative };
};

/**
 * @brief A named material in a device's material library.
 *
 * Visuals reference device materials by name; the material object is shared
 * between the library and the referencing visuals.
 */
struct VN_ROBOTICS_CORE_API DeviceMaterial {
    /// Material name (unique within a device).
    String name;
    /// The material object.
    vn::intrusive_ptr<vn::models::Material> material;
};

/**
 * @brief Device definition data (immutable once handed to a device).
 *
 * Holds the link / joint definitions plus the metadata; a device can only be
 * configured from it. It is created by the caller (builder / loader) and
 * transferred to the device via Device::init, which takes ownership and
 * generates the intermediate data (link / joint views, ends, frame tree).
 *
 * Supports clone() for deep-copying the definition (e.g. one builder snapshot
 * per build()). Owns links and joints with unique ownership.
 */
struct VN_ROBOTICS_CORE_API DeviceData {
    /// Flat string key/value pairs a definition carries beyond its geometry (misc / attachment data).
    using AdditionalParameters = std::map<vn::String, vn::String>;

    DeviceMetadata metadata;
    DeviceKind     kind{ DeviceKind::Other };
    /// Named material library; visuals reference these by name.
    std::vector<DeviceMaterial>         materials;
    std::vector<std::unique_ptr<Link>>  links;
    std::vector<std::unique_ptr<Joint>> joints;
    /// Misc / attachment data a tool or a customer stores with the device; it is not geometry and never affects posing.
    AdditionalParameters additional_parameters;

    DeviceData()                                 = default;
    // Sole ownership, not copyable; the virtual destructor destroys a derived definition data through the base.
    virtual ~DeviceData()                        = default;
    DeviceData(const DeviceData&)                = delete;
    DeviceData& operator=(const DeviceData&)     = delete;
    DeviceData(DeviceData&&) noexcept            = default;
    DeviceData& operator=(DeviceData&&) noexcept = default;

    /**
     * @brief Creates a deep copy of the definition data.
     *
     * Links and joints are deep-copied; joints are rebound against the cloned
     * links.
     *
     * @return A new definition data object of the same type.
     */
    virtual std::unique_ptr<DeviceData> clone() const;

    /**
     * @brief Moves every common field of another definition into this one.
     *
     * @details
     * - The wrap path every device kind needs (`MotionDevice::asMotionData`, `Scanner::asScannerData`) turns a plain
     *   `DeviceData` into its own derived definition; that transfer is ONE list of fields, stated here, so a field added
     *   to `DeviceData` reaches every kind without each wrap path being edited - and without one of them silently
     *   dropping the material library or the misc parameters (`G1`, `G5`).
     * - Nothing is copied: the links and joints keep their pointer identity, so a wrap does not invalidate a caller's
     *   raw pointer into the definition.
     *
     * @param other The definition to move from; it is left empty.
     */
    void takeBaseFrom(DeviceData&& other) noexcept
    {
        metadata              = std::move(other.metadata);
        kind                  = other.kind;
        materials             = std::move(other.materials);
        links                 = std::move(other.links);
        joints                = std::move(other.joints);
        additional_parameters = std::move(other.additional_parameters);
    }

  protected:
    /**
     * @brief Copies the common part (metadata / links / joints), for derived
     *        clone() implementations.
     *
     * @param other The source definition data.
     */
    void copyBaseFrom(const DeviceData& other);
};

/**
 * @brief Base class of all devices in a workcell.
 *
 * A device is a scene-managed object composed of links and joints plus
 * multiple end frames. It inherits its base frame from SceneObject, and every
 * frame it carries (base + joints + ends) is registered in the SceneObject
 * frame registry as a raw pointer. Devices may be mounted on other devices
 * (e.g. a scanner on a robot's TCP) through a parent frame; the world pose
 * then cascades down the parent chain, so a child follows the parent's motion
 * automatically.
 *
 * Ownership:
 *  - The Workcell owns every device (unique ownership).
 *  - The device owns its definition data (DeviceData), which in turn owns the
 *    Link and Joint objects with unique ownership; links_ / joints_ / ends_
 *    are non-owning views generated by init().
 *  - A parent reference is a non-owning frame pointer; a parent must belong to
 *    the same Workcell and must outlive its children (the Workcell detaches
 *    children when a device is removed, and a re-init re-parents the objects
 *    mounted on the replaced joint frames onto the device base frame).
 */
class VN_ROBOTICS_CORE_API Device : public SceneObject {
  protected:
    /**
     * @brief Constructs an empty device; configure it with init().
     */
    Device() = default;

    /**
     * @brief Constructs a device with the given name.
     *
     * @param name The device name.
     */
    explicit Device(const String& name)
    {
        setName(name);
    }

  public:
    /**
     * @brief Destroys the device.
     */
    ~Device() override = default;

    /**
     * @brief Returns the object kind.
     *
     * @return SceneObjectKind::Device.
     */
    SceneObjectKind kind() const override
    {
        return SceneObjectKind::Device;
    }

    /**
     * @brief Returns the device kind (robot, scanner, ...).
     *
     * @return The kind.
     */
    DeviceKind deviceKind() const
    {
        return device_kind_;
    }

    /**
     * @brief Returns the model name (from the metadata).
     *
     * @return The model name, empty when the device is not initialized.
     */
    const String& modelName() const;

    /**
     * @brief Returns the source file path this device was loaded from.
     *
     * @return The source file path, empty when not loaded from a file.
     */
    const std::filesystem::path& filePath() const
    {
        return file_path_;
    }

    /**
     * @brief Sets the source file path this device was loaded from.
     *
     * Used by the IO layer to enable device-file dedup on export.
     *
     * @param path The source file path.
     */
    void setFilePath(const std::filesystem::path& path)
    {
        file_path_ = path;
    }

    /**
     * @brief Returns the device metadata.
     *
     * @return The metadata, empty when the device is not initialized.
     */
    const DeviceMetadata& metadata() const;

    /**
     * @brief Returns the flat key/value parameters the definition carries.
     *
     * @details
     * - Misc / attachment data a tool or a customer stores with a device without it becoming geometry: a projection
     *   radius, a customer code, a vendor field. Posing, drawing and collision never read it (`G13`).
     * - The map belongs to the definition (`DeviceData`), so it clones with the device and travels with its file; a
     *   device that is not initialized answers an empty map.
     *
     * @return The parameters.
     */
    const DeviceData::AdditionalParameters& additionalParameters() const;

    /**
     * @brief Replaces the flat key/value parameters.
     *
     * @details
     * - Only the misc keys change: links, joints, materials and the frame tree are untouched, so no re-init is needed
     *   and every pose the device answers stays the same.
     * - The values live in the definition data, which is what `additionalParameters()` reads back (`G14`).
     *
     * @param parameters The new parameters; an empty map removes them.
     */
    void setAdditionalParameters(const DeviceData::AdditionalParameters& parameters);

    /**
     * @brief Checks whether the device is fully configured and usable.
     *
     * A device becomes valid once init() has built a kinematic chain with at
     * least a base link.
     *
     * @return true when the device is usable.
     */
    virtual bool isValid() const
    {
        return is_valid_;
    }

    /**
     * @brief Configures the device from definition data (takes ownership).
     *
     * After init() the definition is immutable; the device owns it and builds
     * its link / joint views, ends and the coordinate-frame tree from it.
     *
     * @details
     * - Calling init() on an initialized device replaces the previous
     *   definition: its joint frames are destroyed and the new ones are built.
     * - Before the old joint frames are released, every scene object mounted
     *   directly on one of them is re-parented onto the device base frame; the
     *   mounted object's fixed transform is kept, so its world pose changes.
     *   A caller that needs a mount point of the new definition re-mounts it
     *   afterwards. Objects mounted on those objects stay under their parent.
     * - The old joint frames are unlinked from the tree first, so no frame of
     *   the workcell points at freed memory after the call.
     *
     * @param data The device definition data, or null to leave the device
     *             uninitialized.
     * @throws std::logic_error when the definitions are invalid (missing base
     *         link, joint referencing a null link, multiple parents, ...); the
     *         device then keeps its previous definition unchanged.
     */
    virtual void init(std::unique_ptr<DeviceData> data);

    /**
     * @brief Returns the device definition data (non-owning).
     *
     * @return The definition data, or null when not initialized.
     */
    const DeviceData* data() const
    {
        return owned_data_.get();
    }

    /**
     * @brief Returns the device's named material library.
     *
     * Visuals reference these materials by name.
     *
     * @return The materials, empty when the device is not initialized.
     */
    const std::vector<DeviceMaterial>& materials() const
    {
        static const std::vector<DeviceMaterial> s_empty;
        return owned_data_ ? owned_data_->materials : s_empty;
    }

    /**
     * @brief Returns the links of the kinematic chain (chain order).
     *
     * @return The links, non-owning views.
     */
    std::vector<raw_ptr<Link>> links() const
    {
        return links_;
    }

    /**
     * @brief Returns the joints of the kinematic chain (chain order).
     *
     * @return The joints, non-owning views.
     */
    std::vector<raw_ptr<Joint>> joints() const
    {
        return joints_;
    }

    /**
     * @brief Returns the base link.
     *
     * @return The base link, or null when the device is invalid.
     */
    raw_ptr<Link> baseLink() const
    {
        return links_.empty() ? nullptr : links_.front();
    }

    /**
     * @brief Returns the number of end frames.
     *
     * @return The end count.
     */
    std::size_t getNumEnds() const
    {
        return ends_.size();
    }

    /**
     * @brief Returns all end frames.
     *
     * @return The end frames, non-owning views.
     */
    std::vector<raw_ptr<kinematics::Frame>> getEnds() const
    {
        return ends_;
    }

    /**
     * @brief Returns the end frame at the given index.
     *
     * @param index The end index.
     * @return The end frame, or null when out of range.
     */
    raw_ptr<kinematics::Frame> getEnd(std::size_t index) const
    {
        return index < ends_.size() ? ends_[index] : nullptr;
    }

    /**
     * @brief Returns the device's joint values from a scene state.
     *
     * @details
     * - One value per degree of freedom (a fixed joint owns no slot). A joint whose frame the state did not register
     *   (for example a state never set up for this tree, or one set up on a middle frame that registers only its
     *   subtree) keeps its slot and reads zero, so a missing joint never shifts the ones after it.
     *
     * @param state The scene state.
     * @return The joint values, one per dof; empty when the device has no degree of freedom.
     */
    kinematics::Q getQ(const kinematics::State& state) const;

    /**
     * @brief Writes the device's joint values into a scene state.
     *
     * @details
     * - The size is checked against the whole device before the first joint is written, so a rejected vector leaves the
     *   state untouched.
     *
     * @param q The joint values; its size must match the device dof.
     * @param state The scene state to write into.
     * @throws std::logic_error when the device is not initialized (it has no joint to write).
     * @throws std::invalid_argument when q.size() differs from the device dof, or the state did not register one of
     *         the device's joints.
     */
    void setQ(const kinematics::Q& q, kinematics::State& state);

  protected:
    /**
     * @brief Takes ownership of the definition and generates the intermediate
     *        data (link / joint views, ends, frame tree).
     *
     * Called by init(); a second call releases the previous definition, after
     * re-parenting the objects mounted directly on its joint frames and
     * unlinking those frames from the tree.
     *
     * @param data The device definition data.
     * @throws std::logic_error when the definitions are invalid.
     */
    void initDevice(std::unique_ptr<DeviceData> data);

    /**
     * @brief Sets the kind a subclass identity names.
     *
     * @details
     * - This is the kind that stands when a definition names none (`DeviceData::kind == Other`), including after
     *   re-initializing with such a definition; a definition that names a kind overrides it for that init.
     *
     * @param kind The kind.
     */
    void setDeviceKind(DeviceKind kind)
    {
        default_device_kind_ = kind;
        device_kind_         = kind;
    }

    /**
     * @brief Returns the definition data for a content edit.
     *
     * @details
     * - The DEVICE OWNS the data, so editing a field through the pointer it owns does not cast away the constness of a
     *   const object; this accessor states that intent once instead of at each edit site. `data()` stays the read path,
     *   and a caller that only reads uses it (`G4`).
     * - The structure of the definition is not editable this way: a link, a joint or a part is added or removed by
     *   building new data and calling `init()`, because the device's views and frame tree derive from it.
     *
     * @return The definition data, or null when the device is not initialized.
     */
    [[nodiscard]] DeviceData* editableData() const
    {
        return owned_data_.get();
    }

  private:
    /// The kind the subclass names (Other unless setDeviceKind() set it); a definition without a kind keeps it.
    DeviceKind                              default_device_kind_{ DeviceKind::Other };
    DeviceKind                              device_kind_{ DeviceKind::Other };
    std::filesystem::path                   file_path_;
    std::unique_ptr<DeviceData>             owned_data_;
    std::vector<raw_ptr<Link>>              links_;
    std::vector<raw_ptr<Joint>>             joints_;
    std::vector<raw_ptr<kinematics::Frame>> ends_;
    bool                                    is_valid_{ false };
};

VN_ROBOTICS_WORKCELL_NS_END
