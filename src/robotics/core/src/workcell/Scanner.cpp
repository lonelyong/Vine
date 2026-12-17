#include <vine/robotics/workcell/Scanner.hpp>

VN_ROBOTICS_WORKCELL_NS_BEGIN

namespace
{

/**
 * @brief Finds a frame by name in the given object's frame registry.
 */
kinematics::Frame* findFrameByName(const SceneObject& object, const String& name)
{
    for (auto* const frame : object.frames()) {
        if (frame->name() == name) {
            return frame;
        }
    }
    return nullptr;
}

} // namespace

Scanner::Scanner()
{
    setDeviceKind(DeviceKind::Scanner);
}

Scanner::Scanner(const String& name)
  : Device(name)
{
    setDeviceKind(DeviceKind::Scanner);
}

Scanner::~Scanner() = default;

std::unique_ptr<DeviceData> ScannerData::clone() const
{
    auto out = std::make_unique<ScannerData>();
    out->copyBaseFrom(*this);
    for (const auto& cam : cameras) {
        auto c   = std::make_unique<Scanner::Camera>(*cam);
        c->frame = nullptr; // The frame binding is rebuilt from frame_name when the device is constructed.
        out->cameras.push_back(std::move(c));
    }
    for (const auto& proj : projectors) {
        auto p   = std::make_unique<Scanner::Projector>(*proj);
        p->frame = nullptr;
        out->projectors.push_back(std::move(p));
    }
    out->measurement_parameters              = measurement_parameters;
    out->measurement_parameters.origin_frame = nullptr; // rebound by name when the clone is built
    return out;
}

std::unique_ptr<ScannerData> Scanner::asScannerData(std::unique_ptr<DeviceData> data)
{
    // A null definition means "leave the device uninitialized" (Device::init's contract); it must reach initDevice()
    // as null instead of being wrapped into an empty definition that initDevice() would reject as having no base link.
    if (!data) {
        return nullptr;
    }
    // Down-cast the definition data to ScannerData; a plain DeviceData is wrapped to fill in the scanner fields.
    if (auto* const scanner = dynamic_cast<ScannerData*>(data.get())) {
        data.release();
        return std::unique_ptr<ScannerData>(scanner);
    }
    auto sdata = std::make_unique<ScannerData>();
    sdata->takeBaseFrom(std::move(*data));
    return sdata;
}

void Scanner::init(std::unique_ptr<DeviceData> data)
{
    initScanner(asScannerData(std::move(data)));
}

void Scanner::initScanner(std::unique_ptr<ScannerData> data)
{
    // Base construction (link / joint / end views); a device is immutable, so this runs once.
    initDevice(std::move(data));

    // Camera / projector views and their frame bindings (the TF tree is ready once the base construction finished).
    cameras_.clear();
    projectors_.clear();
    if (!this->data()) {
        return;
    }
    const auto* const sdata = static_cast<const ScannerData*>(this->data());
    for (const auto& cam : sdata->cameras) {
        cameras_.push_back(cam.get());
    }
    for (const auto& proj : sdata->projectors) {
        projectors_.push_back(proj.get());
    }

    // Rebind each frame from its frame_name.
    for (auto* const cam : cameras_) {
        if (!cam->frame_name.empty()) {
            cam->frame = findFrameByName(*this, cam->frame_name);
        }
    }
    for (auto* const proj : projectors_) {
        if (!proj->frame_name.empty()) {
            proj->frame = findFrameByName(*this, proj->frame_name);
        }
    }
    bindMeasurementOrigin();
}

ScannerData* Scanner::scannerData() const
{
    // `initScanner` installed a ScannerData, so the down-cast is the identity; it is checked, because an uninitialized
    // scanner has no data at all and a future subclass could hand in something else.
    return dynamic_cast<ScannerData*>(editableData());
}

const Scanner::MeasurementParameters& Scanner::measurementParameters() const
{
    static const MeasurementParameters kEmpty;
    const auto* const                  sdata = scannerData();
    return sdata != nullptr ? sdata->measurement_parameters : kEmpty;
}

void Scanner::setMeasurementParameters(const MeasurementParameters& parameters)
{
    auto* const sdata = scannerData();
    if (sdata == nullptr) {
        return;
    }
    sdata->measurement_parameters = parameters;
    bindMeasurementOrigin();
}

void Scanner::bindMeasurementOrigin()
{
    auto* const sdata = scannerData();
    if (sdata == nullptr) {
        return;
    }
    MeasurementParameters& params = sdata->measurement_parameters;
    params.origin_frame           = nullptr;
    if (!params.origin_frame_name.empty()) {
        params.origin_frame = findFrameByName(*this, params.origin_frame_name);
    }
}

VN_ROBOTICS_WORKCELL_NS_END
