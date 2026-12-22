#pragma once

#include <filesystem>
#include <memory>
#include <stop_token>

#include <vine/String.hpp>
#include <vine/io/Vfs.hpp>
#include <vine/robotics/io/XmlIOBase.hpp>
#include <vine/robotics/io/robot_io_global.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Scanner.hpp>

namespace tinyxml2
{

class XMLDocument;

} // namespace tinyxml2

VN_ROBOTICS_IO_NS_BEGIN

/**
 * @brief Serializes and deserializes devices as XML.
 *
 * The root element is <device>. Loads create the concrete device type from
 * the kind attribute: Scanner -> Scanner, anything else -> MotionDevice.
 *
 * Instances are stateless: all per-operation state lives in the parse/export
 * context, so a DeviceIO object is reentrant and safe to reuse, including
 * from multiple threads (each operation carries its own context). A non-fatal
 * problem (a skipped geometry, material or solver fallback) is emitted to the
 * framework log before the call returns; a load failure throws.
 */
class VN_ROBOTICS_IO_API DeviceIO : public XmlIOBase {
  public:
    /**
     * @brief Load options.
     *
     * @note
     * - Empty on purpose: the file's own metadata `length_unit` is the source of truth on load, and every length is
     *   scaled into the in-memory millimetres. An option here would be a second answer to the same question.
     */
    struct LoadOptions {};

    /**
     * @brief Save options.
     */
    struct SaveOptions {
        /// Unit the exported lengths are written in; the metadata states the same unit.
        workcell::LengthUnit target_len_unit;

        /**
         * @brief Constructs options with the in-memory unit (millimetres).
         */
        SaveOptions()
          : target_len_unit(workcell::LengthUnit::Millimeter)
        {}
    };

  public:
    /**
     * @brief Loads a device from a device package (.rsdev).
     *
     * The package is a zip holding a device.xml (and optional geoms bins);
     * it is opened in memory, never extracted to disk.
     *
     * @param pkg_path The .rsdev file path.
     * @param options  Load options.
     * @param stop     Cancellation observed at the parse checkpoints (materials, links, meshes); a requested stop aborts
     *                 with `std::runtime_error` instead of loading to the end.
     * @return The device, owned by the caller.
     * @throws std::runtime_error on failure or cancellation.
     */
    std::unique_ptr<workcell::Device> loadPkg(const std::filesystem::path& pkg_path, const LoadOptions& options = {}, std::stop_token stop = {});

    /**
     * @brief Loads a device from a device package held in a VFS.
     *
     * Reads device.xml (and its geoms bins) from the VFS root.
     *
     * @param vfs     The virtual file system holding the device resources.
     * @param options Load options.
     * @param stop    Cancellation observed at the parse checkpoints (see loadPkg(path)).
     * @return The device, owned by the caller.
     * @throws std::runtime_error on failure or cancellation.
     */
    std::unique_ptr<workcell::Device> loadPkg(vn::io::Vfs& vfs, const LoadOptions& options = {}, std::stop_token stop = {});

    /**
     * @brief Parses a device's XML and its geoms bins from a VFS.
     *
     * Internal seam: shared with WorkcellIO's loose-workcell loader, which
     * reads a device XML entry from a workcell folder/package tree. It is not
     * one of the file/pkg serialization entry points.
     *
     * @param vfs      The virtual file system.
     * @param vfs_path The virtual path of the device.xml entry.
     * @param options  Load options.
     * @param stop     Cancellation observed at the parse checkpoints (see loadPkg(path)).
     * @return The device, owned by the caller.
     * @throws std::runtime_error on failure or cancellation.
     */
    std::unique_ptr<workcell::Device> parseDeviceXml(vn::io::Vfs& vfs, const std::filesystem::path& vfs_path, const LoadOptions& options = {},
                                                     std::stop_token stop = {});

    /**
     * @brief Exports a device as a device package (.rsdev).
     *
     * The package is a zip holding a device.xml (and optional geoms bins),
     * written directly, without any temporary directory.
     *
     * @param dev The device to save.
     * @param pkg_path The output .rsdev file path.
     * @param options Save options.
     * @throws std::runtime_error on failure.
     */
    void savePkg(const workcell::Device& dev, const std::filesystem::path& pkg_path, const SaveOptions& options = {});

    /**
     * @brief Exports a device's resources into a VFS.
     *
     * Writes device.xml (and its geoms bins) into the VFS root. The entries are
     * added, never replaced, so the target must not hold them yet (an existing
     * entry fails the export with IoError::AlreadyExists).
     *
     * @param dev The device to save.
     * @param vfs The virtual file system to hold the device resources.
     * @param options Save options.
     * @throws std::runtime_error on failure.
     */
    void savePkg(const workcell::Device& dev, vn::io::Vfs& vfs, const SaveOptions& options = {});

  private:
    /**
     * @brief Builds a <device> XML document.
     *
     * @param dev The device.
     * @param ctx Export context (may carry a package VFS for mesh bins).
     * @return The XML document, owned by the caller.
     */
    std::unique_ptr<tinyxml2::XMLDocument> buildDoc(const workcell::Device& dev, ExportContext& ctx);

    /**
     * @brief Parses device XML into a device.
     *
     * @param xml_str The XML content.
     * @param ctx Parse context (may carry a package VFS for mesh bins).
     * @return The device, owned by the caller.
     */
    std::unique_ptr<workcell::Device> parseDoc(const String& xml_str, ParseContext& ctx);

    /**
     * @brief Parses the <device> element into a device.
     *
     * @param ctx Parse context.
     * @param xe_device The device element.
     * @return The device, owned by the caller.
     */
    std::unique_ptr<workcell::Device> parseDeviceInternal(ParseContext& ctx, tinyxml2::XMLElement* xe_device);

    /**
     * @brief Writes a device into a <device> element.
     *
     * @param ctx Export context.
     * @param dev The device.
     * @param xe_device The element to fill.
     */
    void exportDeviceInternal(ExportContext& ctx, const workcell::Device& dev, tinyxml2::XMLElement* xe_device);

    /**
     * @brief Parses a scanner's parts and its measurement volume.
     *
     * @details
     * - Reads every `<camera>` and `<projector>`, then the one `<measurement_parameters>`. An element written before
     *   resolution and clip planes moved out of the intrinsics element is read in that old home, and the earlier
     *   spelling `focus_x`/`focus_y` is read as `focal_x`/`focal_y`.
     *
     * @param ctx Parse context.
     * @param data Receives the parts and the measurement volume.
     * @param xe_device The `<device>` element.
     */
    void parseScanner(ParseContext& ctx, workcell::ScannerData& data, const tinyxml2::XMLElement* xe_device);

    /**
     * @brief Parses one `<camera>` or `<projector>` element.
     *
     * @param ctx Parse context.
     * @param device Receives the frame name, resolution, clip planes and both intrinsics.
     * @param xe The part element.
     */
    void parseOpticalDevice(ParseContext& ctx, workcell::Scanner::PinholeDevice& device, const tinyxml2::XMLElement* xe);

    /**
     * @brief Parses one `<design>` or `<calibrated>` intrinsics element.
     *
     * @param intrinsics Receives the pinhole intrinsics.
     * @param xe The intrinsics element.
     */
    void parseOpticalIntrinsics(workcell::Scanner::PinholeIntrinsics& intrinsics, const tinyxml2::XMLElement* xe);

    /**
     * @brief Parses one view-plane element into the measurement volume.
     *
     * @param ctx Parse context.
     * @param plane Receives the rectangle and its distance.
     * @param xe_owner The `<measurement_parameters>` element.
     * @param tag The plane element name (`near_plane`, `best_plane`, `far_plane`).
     */
    void parseViewPlane(ParseContext& ctx, workcell::Scanner::MeasurementParameters::ViewPlane& plane,
                        const tinyxml2::XMLElement* xe_owner, const char* tag);

    /**
     * @brief Writes a scanner's parts and its measurement volume.
     *
     * @param ctx Export context.
     * @param scanner The scanner.
     * @param xe_device The `<device>` element to fill.
     */
    void exportScanner(ExportContext& ctx, const workcell::Scanner& scanner, tinyxml2::XMLElement* xe_device);

    /**
     * @brief Writes one `<camera>` or `<projector>` element.
     *
     * @param ctx Export context.
     * @param device The part.
     * @param xe The element to fill.
     */
    void exportOpticalDevice(ExportContext& ctx, const workcell::Scanner::PinholeDevice& device, tinyxml2::XMLElement* xe);

    /**
     * @brief Writes one `<design>` or `<calibrated>` intrinsics element.
     *
     * @param intrinsics The pinhole intrinsics.
     * @param xe The part element to add the child to.
     * @param tag The child element name (`design`, `calibrated`).
     */
    void exportOpticalIntrinsics(const workcell::Scanner::PinholeIntrinsics& intrinsics, tinyxml2::XMLElement* xe, const char* tag);

    /**
     * @brief Writes one view-plane element of the measurement volume.
     *
     * @param ctx Export context.
     * @param plane The rectangle and its distance.
     * @param xe_owner The `<measurement_parameters>` element to add the child to.
     * @param tag The plane element name.
     */
    void exportViewPlane(ExportContext& ctx, const workcell::Scanner::MeasurementParameters::ViewPlane& plane, tinyxml2::XMLElement* xe_owner,
                         const char* tag);
};

VN_ROBOTICS_IO_NS_END
