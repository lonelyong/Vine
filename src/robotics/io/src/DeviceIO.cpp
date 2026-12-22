#include <vine/robotics/io/DeviceIO.hpp>

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <tinyxml2.h>

#include <vine/models/ColorMaterial.hpp>
#include <vine/io/DirectoryVfs.hpp>
#include <vine/io/Vfs.hpp>
#include <vine/io/ZipArchive.hpp>
#include <vine/robotics/io/robot_io_global.hpp>
#include <vine/robotics/workcell/MotionDevice.hpp>
#include <vine/robotics/workcell/Scanner.hpp>

#include "IoUtils.hpp"

VN_ROBOTICS_IO_NS_BEGIN

namespace
{

/**
 * @brief Converts a device kind to its XML string.
 *
 * @param kind The device kind.
 * @return The XML string.
 */
const char* kindToStr(workcell::DeviceKind kind)
{
    switch (kind) {
    case workcell::DeviceKind::Manipulator: return "Manipulator";
    case workcell::DeviceKind::ExternalAxis: return "ExternalAxis";
    case workcell::DeviceKind::Positioner: return "Positioner";
    case workcell::DeviceKind::Scanner: return "Scanner";
    case workcell::DeviceKind::Tool: return "Tool";
    default: return "Other";
    }
}

/**
 * @brief Converts an XML string to a device kind.
 *
 * @param str The XML string.
 * @return The device kind.
 */
workcell::DeviceKind kindFromStr(const String& str)
{
    if (str == u8"Manipulator") {
        return workcell::DeviceKind::Manipulator;
    }
    if (str == u8"ExternalAxis") {
        return workcell::DeviceKind::ExternalAxis;
    }
    if (str == u8"Positioner") {
        return workcell::DeviceKind::Positioner;
    }
    if (str == u8"Scanner") {
        return workcell::DeviceKind::Scanner;
    }
    if (str == u8"Tool") {
        return workcell::DeviceKind::Tool;
    }
    return workcell::DeviceKind::Other;
}

/**
 * @brief Converts a String to a C string.
 *
 * @param s The string.
 * @return The UTF-8 byte pointer.
 */
const char* toCStr(const String& s)
{
    return reinterpret_cast<const char*>(s.c_str());
}

/**
 * @brief Reads a double attribute.
 *
 * @param xe The element.
 * @param name The attribute name.
 * @param out Receives the value.
 * @return true when the attribute parsed.
 */
bool getAttrDouble(const tinyxml2::XMLElement* xe, const char* name, double& out)
{
    const char* const value = xe->Attribute(name);
    return value != nullptr && vn::robotics::io::detail::strToDouble(String::fromUtf8(value), out);
}

/**
 * @brief Writes a double attribute.
 *
 * @param xe The element.
 * @param name The attribute name.
 * @param value The value.
 */
void setAttrDouble(tinyxml2::XMLElement* xe, const char* name, double value)
{
    xe->SetAttribute(name, toCStr(vn::robotics::io::detail::doubleToStr(value)));
}

/**
 * @brief Reads an int attribute.
 *
 * @param xe The element.
 * @param name The attribute name.
 * @param out Receives the value.
 * @return true when the attribute parsed.
 */
bool getAttrInt(const tinyxml2::XMLElement* xe, const char* name, int& out)
{
    const char* const value = xe->Attribute(name);
    return value != nullptr && tinyxml2::XMLUtil::ToInt(value, &out);
}

/**
 * @brief Returns an attribute value as a String.
 *
 * @param xe The element.
 * @param name The attribute name.
 * @return The value, or empty.
 */
String attr(const tinyxml2::XMLElement* xe, const char* name)
{
    const char* const value = xe->Attribute(name);
    return value ? String::fromUtf8(value) : String{};
}

} // namespace

std::unique_ptr<workcell::Device> DeviceIO::parseDeviceXml(vn::io::Vfs& vfs, const std::filesystem::path& vfs_path, const LoadOptions& options,
                                                            std::stop_token stop)
{
    (void)options;
    detail::throwIfCancelled(stop);
    ParseOptions opts;
    opts.stop = stop;
    ParseContext ctx(opts);
    ctx.vfs        = &vfs;
    const auto xml = detail::readText(vfs, vfs_path);
    detail::throwIfCancelled(stop);
    if (!xml) {
        throw std::runtime_error("DeviceIO::parseDeviceXml, failed to read vfs file: " + vfs_path.generic_string());
    }
    auto device = parseDoc(xml.value(), ctx);
    detail::throwIfCancelled(stop);
    detail::flushWarnings(ctx.msgs);
    return device;
}

std::unique_ptr<workcell::Device> DeviceIO::parseDoc(const String& xml_str, ParseContext& ctx)
{
    tinyxml2::XMLDocument doc;
    doc.Parse(toCStr(xml_str));
    if (doc.Error()) {
        throw std::runtime_error(std::string("DeviceIO::parseDeviceXml, failed to parse device xml: ") + doc.ErrorStr());
    }
    auto* const xe_device = doc.FirstChildElement("device");
    if (xe_device == nullptr) {
        throw std::runtime_error("DeviceIO::parseDeviceXml, no <device> root element found.");
    }
    return parseDeviceInternal(ctx, xe_device);
}

std::unique_ptr<workcell::Device> DeviceIO::parseDeviceInternal(ParseContext& ctx, tinyxml2::XMLElement* xe_device)
{
    detail::throwIfCancelled(ctx.options.stop);
    // ---- version ----
    uint16_t major = 0, minor = 0;
    parseVersion(ctx, major, minor, xe_device);
    if (major != VN_ROBOTICS_IO_VERSION_MAJOR || minor != VN_ROBOTICS_IO_VERSION_MINOR) {
        throw std::runtime_error("DeviceIO::parseDeviceInternal, unsupported version: " + std::to_string(major) + "." + std::to_string(minor));
    }

    // ---- identity / kind ----
    const String               name     = attr(xe_device, "name");
    const String               kind_str = attr(xe_device, "kind");
    const workcell::DeviceKind kind     = kindFromStr(kind_str);

    // ---- metadata (carries the length unit) ----
    workcell::DeviceMetadata meta;
    if (auto* const xe_meta = xe_device->FirstChildElement("metadata")) {
        parseDeviceMetadata(ctx, meta, xe_meta);
    }
    if (meta.name.empty()) {
        meta.name = name;
    }
    // Length scale: file unit -> in-memory mm. Every length below is multiplied by it, so the metadata is normalized
    // to the in-memory unit afterwards: after this point the field describes the numbers it sits next to.
    const double file_value      = meta.length_unit == workcell::LengthUnit::Meter ? static_cast<double>(workcell::LengthUnit::Meter)
                                                                                   : static_cast<double>(workcell::LengthUnit::Millimeter);
    ctx.options.len_unit_scaling = static_cast<double>(workcell::LengthUnit::Millimeter) / file_value;
    meta.length_unit             = workcell::LengthUnit::Millimeter;

    // ---- additional (misc) parameters ----
    workcell::DeviceData::AdditionalParameters additional_parameters;
    if (const auto* xe_params = xe_device->FirstChildElement("additional_parameters")) {
        for (const auto* xe_string = xe_params->FirstChildElement("string"); xe_string != nullptr;
             xe_string           = xe_string->NextSiblingElement("string")) {
            const String parameter_name = attr(xe_string, "name");
            if (!parameter_name.empty()) {
                additional_parameters[parameter_name] = attr(xe_string, "value");
            }
        }
    }

    // ---- materials (named library, visual references resolve against it) ----
    std::vector<workcell::DeviceMaterial> materials;
    if (auto* const xe_materials = xe_device->FirstChildElement("materials")) {
        for (auto* xe_mat = xe_materials->FirstChildElement("material"); xe_mat; xe_mat = xe_mat->NextSiblingElement("material")) {
            detail::throwIfCancelled(ctx.options.stop);
            const String mat_name = attr(xe_mat, "name");
            if (mat_name.empty()) {
                continue;
            }
            auto material = parseMaterial(ctx, xe_mat);
            if (material) {
                ctx.materials_by_name[mat_name] = material;
                materials.push_back(workcell::DeviceMaterial{ mat_name, material });
            }
        }
    }

    // ---- links ----
    std::vector<std::unique_ptr<workcell::Link>> links;
    std::map<String, rptr<workcell::Link>>    link_by_name;
    for (auto* xe_link = xe_device->FirstChildElement("link"); xe_link; xe_link = xe_link->NextSiblingElement("link")) {
        detail::throwIfCancelled(ctx.options.stop);
        auto link = std::make_unique<workcell::Link>(String());
        parseLink(ctx, *link, xe_link);
        link_by_name[link->name()] = link.get();
        links.push_back(std::move(link));
    }
    detail::throwIfCancelled(ctx.options.stop);
    if (links.empty()) {
        throw std::runtime_error("DeviceIO::parseDeviceInternal, no <link> elements found.");
    }

    // ---- joints ----
    std::vector<std::unique_ptr<workcell::Joint>> joints;
    for (auto* xe_joint = xe_device->FirstChildElement("joint"); xe_joint; xe_joint = xe_joint->NextSiblingElement("joint")) {
        detail::throwIfCancelled(ctx.options.stop);
        joints.push_back(parseJoint(ctx, xe_joint, link_by_name));
    }

    // ---- device by kind ----
    std::unique_ptr<workcell::Device>     dev;
    std::unique_ptr<workcell::DeviceData> data;
    if (kind == workcell::DeviceKind::Scanner) {
        auto sdata = std::make_unique<workcell::ScannerData>();
        parseScanner(ctx, *sdata, xe_device);
        data = std::move(sdata);
        dev  = std::make_unique<workcell::Scanner>();
    }
    else {
        auto mdata  = std::make_unique<workcell::MotionDeviceData>();
        mdata->kind = kind;
        data        = std::move(mdata);
        dev         = std::make_unique<workcell::MotionDevice>();
    }

    data->metadata  = std::move(meta);
    data->materials = std::move(materials);
    data->additional_parameters = std::move(additional_parameters);
    data->links     = std::move(links);
    data->joints    = std::move(joints);

    try {
        dev->init(std::move(data));
    }
    catch (const std::exception& e) {
        throw std::runtime_error(std::string("DeviceIO::parseDeviceInternal, failed to initialize the device: ") + e.what());
    }

    // `MotionDevice::init()` applies the metadata's recorded solver preference, so the loader only STATES when that
    // preference could not be honoured: a warning is the loader's fact, the fallback is the model's rule.
    if (const auto motion = dynamic_cast<workcell::MotionDevice*>(dev.get())) {
        const kinematics::IKSolverType recorded = motion->metadata().ik_solver_type;
        if (motion->kinematics() && recorded != kinematics::IKSolverType::None &&
            motion->kinematics()->ikSolverType() != recorded) {
            detail::appendWarning(ctx.msgs,
                                  "DeviceIO::parseDeviceInternal, the recorded analytic IK solver does not fit "
                                  "the chain; using the iterative solver.");
        }
    }
    dev->setName(dev->metadata().name);
    return dev;
}

std::unique_ptr<tinyxml2::XMLDocument> DeviceIO::buildDoc(const workcell::Device& dev, ExportContext& ctx)
{
    auto        doc       = std::make_unique<tinyxml2::XMLDocument>();
    auto* const xe_device = doc->NewElement("device");
    const auto& meta      = dev.metadata();
    xe_device->SetAttribute("name", toCStr(!meta.name.empty() ? meta.name : meta.model));
    xe_device->SetAttribute("kind", kindToStr(dev.deviceKind()));
    exportVersion(ctx, VN_ROBOTICS_IO_VERSION_MAJOR, VN_ROBOTICS_IO_VERSION_MINOR, xe_device);
    doc->InsertEndChild(xe_device);
    exportDeviceInternal(ctx, dev, xe_device);
    return doc;
}

std::unique_ptr<workcell::Device> DeviceIO::loadPkg(const std::filesystem::path& pkg_path, const LoadOptions& options, std::stop_token stop)
{
    detail::throwIfCancelled(stop);
    // Only the archive index is read up front; entries decompress on demand.
    auto pkg = vn::io::ZipArchive::open(pkg_path, vn::io::ZipArchive::OpenMode::ReadOnly);
    if (!pkg) {
        throw std::runtime_error("DeviceIO::loadPkg, not a valid device package: " + pkg_path.string());
    }
    auto dev = loadPkg(*pkg, options, stop);
    dev->setFilePath(pkg_path);
    return dev;
}

std::unique_ptr<workcell::Device> DeviceIO::loadPkg(vn::io::Vfs& vfs, const LoadOptions& options, std::stop_token stop)
{
    return parseDeviceXml(vfs, std::filesystem::path(u8"device.xml"), options, stop);
}

void DeviceIO::savePkg(const workcell::Device& dev, const std::filesystem::path& pkg_path, const SaveOptions& options)
{
    vn::io::ZipArchive vfs;
    savePkg(dev, vfs, options);
    if (vfs.saveAs(pkg_path) != vn::io::IoError::Ok) {
        throw std::runtime_error("DeviceIO::savePkg, failed to write package file: " + pkg_path.string());
    }
}

void DeviceIO::savePkg(const workcell::Device& dev, vn::io::Vfs& vfs, const SaveOptions& options)
{
    // In-memory lengths are millimetres; the written numbers are the target unit and the metadata states the same one.
    // 200 mm becomes 0.2 when the target is metres, so the scale is target / millimetre.
    const double target_value = options.target_len_unit == workcell::LengthUnit::Meter ? static_cast<double>(workcell::LengthUnit::Meter)
                                                                                       : static_cast<double>(workcell::LengthUnit::Millimeter);
    ExportOptions opts;
    opts.len_unit_scaling = target_value / static_cast<double>(workcell::LengthUnit::Millimeter);
    ExportContext ctx(opts);
    ctx.length_unit          = options.target_len_unit;
    ctx.vfs                  = &vfs;
    const auto           doc = buildDoc(dev, ctx);
    tinyxml2::XMLPrinter printer;
    doc->Print(&printer);
    // CStrSize() counts the terminating NUL the printer appends, and the document is the text without it.
    const String xml = String::fromUtf8(std::string_view(printer.CStr(), printer.CStrSize() - 1));
    if (detail::writeText(vfs, std::filesystem::path(u8"device.xml"), xml) != vn::io::IoError::Ok) {
        throw std::runtime_error("DeviceIO::savePkg, failed to write device.xml into the vfs.");
    }
    detail::flushWarnings(ctx.msgs);
}

void DeviceIO::exportDeviceInternal(ExportContext& ctx, const workcell::Device& dev, tinyxml2::XMLElement* xe_device)
{
    exportDeviceMetadata(ctx, dev.metadata(), xe_device);

    // Misc / attachment data: device-level and kind-independent, so it is written for every device; an empty map writes
    // no element, which keeps an untouched file byte-for-byte what it was.
    if (const auto& parameters = dev.additionalParameters(); !parameters.empty()) {
        auto* const xe_params = xe_device->GetDocument()->NewElement("additional_parameters");
        for (const auto& [parameter_name, parameter_value] : parameters) {
            auto* const xe_string = xe_device->GetDocument()->NewElement("string");
            xe_string->SetAttribute("name", toCStr(parameter_name));
            xe_string->SetAttribute("value", toCStr(parameter_value));
            xe_params->LinkEndChild(xe_string);
        }
        xe_device->LinkEndChild(xe_params);
    }

    // Named material library; visuals reference these by name.
    if (const auto* const data = dev.data()) {
        if (!data->materials.empty()) {
            auto xe_materials = xe_device->GetDocument()->NewElement("materials");
            for (const auto& entry : data->materials) {
                const auto* const color = dynamic_cast<const vn::models::ColorMaterial*>(entry.material.get());
                if (color == nullptr) {
                    detail::appendWarning(ctx.msgs, "DeviceIO::exportDeviceInternal, unsupported material type in library, skipped.");
                    continue;
                }
                const auto& c      = color->color();
                std::string rgba   = std::string(detail::doubleToStr(c.r).as_std_str()) + " " + std::string(detail::doubleToStr(c.g).as_std_str()) + " " +
                                     std::string(detail::doubleToStr(c.b).as_std_str()) + " " + std::string(detail::doubleToStr(c.a).as_std_str());
                auto        xe_mat = xe_device->GetDocument()->NewElement("material");
                xe_mat->SetAttribute("name", toCStr(entry.name));
                xe_mat->SetAttribute("color", rgba.c_str());
                xe_materials->LinkEndChild(xe_mat);
            }
            xe_device->LinkEndChild(xe_materials);
        }
    }

    for (const auto* const link : dev.links()) {
        exportLink(ctx, *link, xe_device);
    }
    for (const auto* const joint : dev.joints()) {
        exportJoint(ctx, *joint, xe_device);
    }

    if (const auto* const scanner = dynamic_cast<const workcell::Scanner*>(&dev)) {
        exportScanner(ctx, *scanner, xe_device);
    }
}

void DeviceIO::parseScanner(ParseContext& ctx, workcell::ScannerData& data, const tinyxml2::XMLElement* xe_device)
{
    for (const auto* xe_cam = xe_device->FirstChildElement("camera"); xe_cam != nullptr;
         xe_cam           = xe_cam->NextSiblingElement("camera")) {
        auto cam = std::make_unique<workcell::Scanner::Camera>();
        parseOpticalDevice(ctx, *cam, xe_cam);
        data.cameras.push_back(std::move(cam));
    }
    for (const auto* xe_projector = xe_device->FirstChildElement("projector"); xe_projector != nullptr;
         xe_projector           = xe_projector->NextSiblingElement("projector")) {
        auto projector = std::make_unique<workcell::Scanner::Projector>();
        parseOpticalDevice(ctx, *projector, xe_projector);
        data.projectors.push_back(std::move(projector));
    }

    const auto* const xe_params = xe_device->FirstChildElement("measurement_parameters");
    if (xe_params == nullptr) {
        return;
    }
    workcell::Scanner::MeasurementParameters& params = data.measurement_parameters;
    params.origin_frame_name                         = attr(xe_params, "origin");
    parseViewPlane(ctx, params.near_plane, xe_params, "near_plane");
    parseViewPlane(ctx, params.best_plane, xe_params, "best_plane");
    if (xe_params->FirstChildElement("best_plane") == nullptr) {
        // The reference tool's older tag names the same plane; a file written with it still loads.
        parseViewPlane(ctx, params.best_plane, xe_params, "standard_plane");
    }
    parseViewPlane(ctx, params.far_plane, xe_params, "far_plane");
}

void DeviceIO::parseOpticalDevice(ParseContext& ctx, workcell::Scanner::PinholeDevice& device, const tinyxml2::XMLElement* xe)
{
    device.frame_name                = attr(xe, "frame");
    const auto* const xe_design      = xe->FirstChildElement("design");
    const auto* const xe_calibrated  = xe->FirstChildElement("calibrated");
    if (xe_design != nullptr) {
        parseOpticalIntrinsics(device.design_intrinsics, xe_design);
    }
    if (xe_calibrated != nullptr) {
        parseOpticalIntrinsics(device.calibrated_intrinsics, xe_calibrated);
    }

    // Resolution and clip planes belong to the PART. A file written before they moved out of the intrinsics element
    // keeps them there, so they are read from `<design>` (then `<calibrated>`) when the part does not state them: one
    // meaning, two homes, and the part element wins.
    const auto* const legacy = xe_design != nullptr ? xe_design : xe_calibrated;
    const auto        read_int = [&](const char* name, int& out) {
        int value = 0;
        if (getAttrInt(xe, name, value) || (legacy != nullptr && getAttrInt(legacy, name, value))) {
            out = value;
        }
    };
    const auto read_length = [&](const char* name, double& out) {
        if (getAttrDouble(xe, name, out) || (legacy != nullptr && getAttrDouble(legacy, name, out))) {
            out *= ctx.options.len_unit_scaling;
        }
    };
    read_int("width", device.width);
    read_int("height", device.height);
    read_length("near", device.near_plane);
    read_length("far", device.far_plane);
}

void DeviceIO::parseOpticalIntrinsics(workcell::Scanner::PinholeIntrinsics& intrinsics, const tinyxml2::XMLElement* xe)
{
    // The current spelling; `focus_x`/`focus_y` is what the earlier scanner block called the same two numbers.
    if (!getAttrDouble(xe, "focal_x", intrinsics.focal_x)) {
        getAttrDouble(xe, "focus_x", intrinsics.focal_x);
    }
    if (!getAttrDouble(xe, "focal_y", intrinsics.focal_y)) {
        getAttrDouble(xe, "focus_y", intrinsics.focal_y);
    }
    getAttrDouble(xe, "center_x", intrinsics.center_x);
    getAttrDouble(xe, "center_y", intrinsics.center_y);
}

void DeviceIO::parseViewPlane(ParseContext& ctx, workcell::Scanner::MeasurementParameters::ViewPlane& plane,
                              const tinyxml2::XMLElement* xe_owner, const char* tag)
{
    const auto* const xe = xe_owner->FirstChildElement(tag);
    if (xe == nullptr) {
        return;
    }
    if (getAttrDouble(xe, "width", plane.width)) {
        plane.width *= ctx.options.len_unit_scaling;
    }
    if (getAttrDouble(xe, "height", plane.height)) {
        plane.height *= ctx.options.len_unit_scaling;
    }
    if (getAttrDouble(xe, "distance", plane.distance)) {
        plane.distance *= ctx.options.len_unit_scaling;
    }
}

void DeviceIO::exportScanner(ExportContext& ctx, const workcell::Scanner& scanner, tinyxml2::XMLElement* xe_device)
{
    for (const auto* const cam : scanner.cameras()) {
        auto* const xe_cam = xe_device->GetDocument()->NewElement("camera");
        exportOpticalDevice(ctx, *cam, xe_cam);
        xe_device->LinkEndChild(xe_cam);
    }
    for (const auto* const projector : scanner.projectors()) {
        auto* const xe_projector = xe_device->GetDocument()->NewElement("projector");
        exportOpticalDevice(ctx, *projector, xe_projector);
        xe_device->LinkEndChild(xe_projector);
    }

    const workcell::Scanner::MeasurementParameters& params    = scanner.measurementParameters();
    auto* const                                     xe_params = xe_device->GetDocument()->NewElement("measurement_parameters");
    // The bound frame answers the live name (a frame may have been renamed after loading); the parsed name is the
    // fallback for a definition that was never built into a device.
    if (params.origin_frame != nullptr) {
        xe_params->SetAttribute("origin", toCStr(params.origin_frame->name()));
    }
    else if (!params.origin_frame_name.empty()) {
        xe_params->SetAttribute("origin", toCStr(params.origin_frame_name));
    }
    exportViewPlane(ctx, params.near_plane, xe_params, "near_plane");
    exportViewPlane(ctx, params.best_plane, xe_params, "best_plane");
    exportViewPlane(ctx, params.far_plane, xe_params, "far_plane");
    xe_device->LinkEndChild(xe_params);
}

void DeviceIO::exportOpticalDevice(ExportContext& ctx, const workcell::Scanner::PinholeDevice& device, tinyxml2::XMLElement* xe)
{
    xe->SetAttribute("frame", toCStr(device.frame != nullptr ? device.frame->name() : device.frame_name));
    xe->SetAttribute("width", device.width);
    xe->SetAttribute("height", device.height);
    setAttrDouble(xe, "near", device.near_plane * ctx.options.len_unit_scaling);
    setAttrDouble(xe, "far", device.far_plane * ctx.options.len_unit_scaling);
    exportOpticalIntrinsics(device.design_intrinsics, xe, "design");
    exportOpticalIntrinsics(device.calibrated_intrinsics, xe, "calibrated");
}

void DeviceIO::exportOpticalIntrinsics(const workcell::Scanner::PinholeIntrinsics& intrinsics, tinyxml2::XMLElement* xe, const char* tag)
{
    auto* const xe_intrinsics = xe->GetDocument()->NewElement(tag);
    setAttrDouble(xe_intrinsics, "focal_x", intrinsics.focal_x);
    setAttrDouble(xe_intrinsics, "focal_y", intrinsics.focal_y);
    setAttrDouble(xe_intrinsics, "center_x", intrinsics.center_x);
    setAttrDouble(xe_intrinsics, "center_y", intrinsics.center_y);
    xe->LinkEndChild(xe_intrinsics);
}

void DeviceIO::exportViewPlane(ExportContext& ctx, const workcell::Scanner::MeasurementParameters::ViewPlane& plane,
                               tinyxml2::XMLElement* xe_owner, const char* tag)
{
    auto* const xe = xe_owner->GetDocument()->NewElement(tag);
    setAttrDouble(xe, "width", plane.width * ctx.options.len_unit_scaling);
    setAttrDouble(xe, "height", plane.height * ctx.options.len_unit_scaling);
    setAttrDouble(xe, "distance", plane.distance * ctx.options.len_unit_scaling);
    xe_owner->LinkEndChild(xe);
}

VN_ROBOTICS_IO_NS_END
