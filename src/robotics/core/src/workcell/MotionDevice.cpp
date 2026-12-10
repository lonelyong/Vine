#include <vine/robotics/workcell/MotionDevice.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

MotionDevice::MotionDevice() = default;

MotionDevice::MotionDevice(const String& name)
  : Device(name)
{}

MotionDevice::~MotionDevice() = default;

std::unique_ptr<DeviceData> MotionDeviceData::clone() const
{
    auto out = std::make_unique<MotionDeviceData>();
    out->copyBaseFrom(*this);
    return out;
}

std::unique_ptr<MotionDeviceData> MotionDevice::asMotionData(std::unique_ptr<DeviceData> data)
{
    // Down-cast the definition data to MotionDeviceData; a plain DeviceData is wrapped to fill in the motion fields.
    auto* const                       raw = data.release();
    std::unique_ptr<MotionDeviceData> motion_data(dynamic_cast<MotionDeviceData*>(raw));
    if (!motion_data) {
        motion_data = std::make_unique<MotionDeviceData>();
        if (raw) {
            motion_data->takeBaseFrom(std::move(*raw));
            delete raw;
        }
    }
    return motion_data;
}

void MotionDevice::init(std::unique_ptr<DeviceData> data)
{
    initMotion(asMotionData(std::move(data)));
}

void MotionDevice::initMotion(std::unique_ptr<MotionDeviceData> data)
{
    // Base construction: the link / joint / end views.
    initDevice(std::move(data));

    // A failed base construction (no joints, or no end) clears the motion cache, so an empty device still reads consistently.
    if (!isValid() || !getEnd(0)) {
        kinematics_.reset();
        home_q_              = kinematics::Q{};
        lower_bounds_        = kinematics::Q{};
        upper_bounds_        = kinematics::Q{};
        velocity_limits_     = kinematics::Q{};
        acceleration_limits_ = kinematics::Q{};
        return;
    }

    // Every motion device is a serial chain today: the kinematics model runs from the base frame to the first end.
    kinematics_ = std::make_unique<kinematics::SerialKinematics>(baseFrame(), getEnd(0));

    // The definition RECORDS the IK solver it prefers, and the preference is applied HERE because `init()` is the one
    // door a definition enters through - a package read from a file and a definition installed by an edit then answer
    // the same solver. `None` means "no preference recorded" (an older file) and leaves the default in place, the rule
    // the loader stated before it asked `init()` for the device. An analytic solver the chain cannot use falls back to
    // the iterative one: keeping it would leave the device with no IK at all.
    const kinematics::IKSolverType recorded = metadata().ik_solver_type;
    if (recorded != kinematics::IKSolverType::None) {
        kinematics_->setIKSolverType(recorded);
        const kinematics::IKSolver* const solver = kinematics_->ikSolver();
        if (recorded != kinematics::IKSolverType::Iterative && (solver == nullptr || !solver->isValid())) {
            kinematics_->setIKSolverType(kinematics::IKSolverType::Iterative);
        }
    }

    // Derive the motion range and the speed / acceleration limits (per degree of freedom) from the kinematics.
    lower_bounds_        = kinematics_->lowerBounds();
    upper_bounds_        = kinematics_->upperBounds();
    velocity_limits_     = kinematics_->maxVelocityLimits();
    acceleration_limits_ = kinematics_->maxAccelerationLimits();

    // Default home pose: the joint state closest to 0 that is inside the motion range; an unbounded joint (lower >= upper) homes at 0.
    home_q_ = kinematics::Q{};
    for (std::size_t i = 0; i < lower_bounds_.size(); ++i) {
        double value = 0.0;
        if (lower_bounds_[i] < upper_bounds_[i] && (value < lower_bounds_[i] || value > upper_bounds_[i])) {
            value = (lower_bounds_[i] + upper_bounds_[i]) * 0.5;
        }
        home_q_.append(value);
    }
}

VN_ROBOTICS_WORKCELL_NS_END
