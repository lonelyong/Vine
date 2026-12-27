#include <vine/graphics/CameraManipulator.hpp>

#include <atomic>

VN_GRAPHICS_NS_BEGIN

namespace
{

/**
 * @brief The process-wide navigation preference; `Orbit` until an application states otherwise.
 *
 * A function-local static, not a global object: nothing reads it before the first manipulator or preference call, and
 * the value has no ordering requirement against other translation units. ATOMIC because it is a global that a
 * manipulator may be constructed against from a loader thread, while the pick comes from the window's thread.
 *
 * @return The stored preference.
 */
std::atomic<CameraManipulator::Mode>& preferredModeSlot()
{
    static std::atomic<CameraManipulator::Mode> s_mode{ CameraManipulator::Mode::Orbit };
    return s_mode;
}

/**
 * @brief The signal raised when the preference changes.
 *
 * Function-local for the same reason as the value: a manipulator constructed during static initialization finds an
 * already-constructed signal.
 *
 * @return The process-wide signal.
 */
vn::Signal<CameraManipulator::Mode>& preferredModeSignalSlot()
{
    static vn::Signal<CameraManipulator::Mode> s_signal;
    return s_signal;
}

} // namespace

CameraManipulator::CameraManipulator(rptr<Camera> camera)
  : camera_(camera)
  , mode_(preferredMode())
{
    // FOLLOW THE PREFERENCE FROM BIRTH: a manipulator is built by whatever assembles a view's picture, and "turntable
    // or trackball" is not that caller's fact. The subscription dies with the manipulator (see vn::Connection), so a
    // closed view stops listening without a teardown hook.
    preferred_mode_connection_ = preferredModeChanged().connect([this](Mode mode) { setMode(mode); });
}

CameraManipulator::~CameraManipulator() = default;

rptr<Camera> CameraManipulator::camera() const
{
    return camera_;
}

CameraManipulator::Mode CameraManipulator::mode() const
{
    return mode_;
}

void CameraManipulator::setMode(Mode m)
{
    mode_ = m;
}

CameraManipulator::Mode CameraManipulator::preferredMode()
{
    return preferredModeSlot().load(std::memory_order_relaxed);
}

void CameraManipulator::setPreferredMode(Mode mode)
{
    // A no-op write raises nothing: the persistence link of a host writes the preference it just read from the
    // configuration, and that write must not come back as a change.
    if (preferredModeSlot().exchange(mode, std::memory_order_relaxed) == mode) {
        return;
    }
    preferredModeSignalSlot().trigger(mode);
}

vn::Signal<CameraManipulator::Mode>& CameraManipulator::preferredModeChanged()
{
    return preferredModeSignalSlot();
}

void CameraManipulator::setPresentedCamera(const CameraSnapshot& picture)
{
    // AN EMPTY SNAPSHOT MEANS "no picture to aim at", which is the same answer as never having been given one: queries
    // fall back to the live camera (see the declaration).
    if (!picture.present) {
        presented_camera_.reset();
        return;
    }
    presented_camera_ = picture;
}

void CameraManipulator::clearPresentedCamera()
{
    presented_camera_.reset();
}

const std::optional<CameraSnapshot>& CameraManipulator::presentedCamera() const
{
    return presented_camera_;
}

bool CameraManipulator::fitToScreen()
{
    return false;
}

void CameraManipulator::home()
{}

bool CameraManipulator::orientTo(const ViewOrientation& orientation)
{
    (void)orientation;
    return false;
}

VN_GRAPHICS_NS_END
