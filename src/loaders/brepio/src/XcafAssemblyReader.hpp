#pragma once

#if defined(VN_BREPIO_HAS_OCCT)

#include <cstdint>
#include <filesystem>
#include <istream>

#include <vine/Ptr.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/progress/ProgressScope.hpp>

VN_BREPIO_NS_BEGIN

namespace detail
{

/**
 * @brief Reads an immutable assembly source from @p file_path with the reader @p format names.
 *
 * @details
 * - STEP and IGES use the XCAF product path so shared definitions, occurrences, names and transforms survive;
 *   BREP has no product structure and becomes one synthetic part over the bodies of its top-level shapes.
 * - STEP and IGES dedicate `kParseShare` of the read band to parsing and `kAssemblyConversionShare` to converting
 *   the XCAF labels into `brep::Assembly` values; the rest translates. BREP reserves the same conversion share
 *   after its shape reader. Conversion extracts the product graph under the XCAF document lock and materializes body
 *   topology after releasing it, reporting progress per completed body and observing cancellation.
 *
 * @param file_path File to read; its extension selects the format.
 * @param format    Format to parse as; not BrepFormat::Unknown.
 * @param scope     The load's reporting band; cancellation ends the read at the next stage or body.
 * @return The assembly source, or null when the read failed, produced no bodies or was cancelled.
 */
[[nodiscard]] vn::sptr<const vn::brep::Assembly> readAssemblyFromFile(const std::filesystem::path& file_path,
                                                                      BrepFormat format,
                                                                      vn::progress::ProgressScope& scope);

/**
 * @brief Reads an immutable assembly source from @p in with the reader @p format names.
 *
 * @details
 * - Follows the same format and progress split as `readAssemblyFromFile()`; an IGES stream still uses OCCT 8's
 *   stream rule (the read fails and yields no assembly), while STEP and BREP streams are read directly.
 *
 * @param in          Stream holding the document; read to its end or until cancellation.
 * @param byte_length Document length in bytes; 0 when unknown.
 * @param format      Format to parse as; not BrepFormat::Unknown.
 * @param scope       The load's reporting band; cancellation ends the read at the next stage or body.
 * @return The assembly source, or null when the read failed, produced no bodies or was cancelled.
 */
[[nodiscard]] vn::sptr<const vn::brep::Assembly> readAssemblyFromStream(std::istream& in, std::uint64_t byte_length,
                                                                        BrepFormat format,
                                                                        vn::progress::ProgressScope& scope);

} // namespace detail

VN_BREPIO_NS_END

#endif // defined(VN_BREPIO_HAS_OCCT)
