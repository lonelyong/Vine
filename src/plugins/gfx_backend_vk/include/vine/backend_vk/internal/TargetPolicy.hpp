#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <optional>

#include <volk.h>

#include <vine/backend_vk/internal/TargetPlan.hpp>
#include <vine/graphics/RenderDiagnostic.hpp>
#include <vine/graphics/RenderTarget.hpp>

VN_BACKEND_VK_NS_BEGIN

struct DeviceFacts;

/**
 * @brief WHY A TARGET BUILD WAS REFUSED: one cause per condition that has its own repair.
 *
 * @details
 * - The enum IS the target table's episode table: `Count` ends the list, so adding a cause extends both the
 *   cause-indexed episode set and this value without a second list.
 * - Policy causes are answered by `TargetPolicy`; application causes (`ResizeFailed`, `BuildFailed`) are answered by
 *   the table after a driver call failed. Both share one enum because a host reasons about one target's refusal cause.
 */
enum class TargetRefusalCause : std::uint8_t
{
    SizeUnknown,       ///< A target with an unusable extent (0 in a dimension) was left unbuilt.
    Extent,            ///< A target's extent is above the device's target ceiling.
    Samples,           ///< A target asked for a sample count this device does not offer.
    SamplesDepth,      ///< A multisampled target declared its depth readable on a device without a depth resolve mode.
    BorrowSamples,     ///< A multisampled target tried to borrow its depth.
    BorrowSource,      ///< A borrower named itself or a lender this device has not built (or one with no depth).
    BorrowUnreadable,  ///< A borrower named a lender whose multisampled depth has no single-sample picture.
    BorrowExtent,      ///< A borrower's extent differs from its lender's.
    BorrowSourceInUse, ///< A target another live target borrows its depth from tried to rebuild without its own depth picture.
    TooManyColors,     ///< A target asked for more colour attachments than the device (or the API) allows.
    ColorFormat,       ///< A target asked for a colour format this device cannot serve as a target.
    ResizeFailed,      ///< A target's attachments could not be rebuilt at a new extent.
    BuildFailed,       ///< A target's attachments could not be built (a created image/view failed).
    Count,             ///< Not a cause: the number of causes.
};

/** @brief Returns the bit standing for @p cause in a cleared-cause mask. */
constexpr std::uint32_t targetCauseBit(const TargetRefusalCause cause) noexcept
{
    return std::uint32_t{ 1U } << static_cast<std::uint32_t>(cause);
}

/**
 * @brief One target refusal as a VALUE: cause, optional limit and the format that failed (no prebuilt sentence).
 *
 * @details
 * - The sentence is built only when the owning episode's report gate is open, so a target refused every frame costs
 *   no string construction after the first report.
 */
struct TargetRefusal {
    TargetRefusalCause                    cause{ TargetRefusalCause::SizeUnknown };
    std::optional<vn::graphics::DiagnosticLimit> limit{};
    std::optional<vn::graphics::RenderTarget::ColorFormat> color_format{};
};

/**
 * @brief The lender facts a target request needs, copied as values from the lender record under the map lock.
 *
 * @details
 * - No pointer to the lender record crosses into `TargetPolicy`: validation is pure over these values, so it cannot
 *   touch a live Vulkan handle, a lock or the map.
 */
struct TargetLenderFacts {
    bool                            requested{ false };           ///< The host named a depth source.
    bool                            is_self{ false };             ///< The source is the target itself.
    bool                            built{ false };               ///< The lender record has built attachments.
    bool                            has_depth{ false };           ///< The lender's shape declares a depth attachment.
    bool                            borrows_depth{ false };       ///< The lender itself borrows its depth (no chain allowed).
    bool                            has_picture{ false };         ///< The lender owns a sampleable depth picture.
    bool                            picture_view_valid{ false };  ///< The lender's picture view handle is non-null.
    int                             width{ 0 };                   ///< The lender's built extent.
    int                             height{ 0 };                  ///< The lender's built extent.
};

/**
 * @brief ONE TARGET REQUEST as a reusable value: extent, shape, declared readability and borrowing facts.
 *
 * @details
 * - Extracted once per `TargetTable::ensure` into the table's scratch storage; its vectors keep their capacity across
 *   calls, so a steady frame resolves a target without building small vectors per pass.
 * - `wanted` carries the final shape `planTarget` compares; borrowing validation writes the lender's depth format into
 *   it before the policy runs.
 */
struct TargetRequest {
    TargetDesc        wanted{};
    /// Whether the current record's borrow edge differs from this request's (including a rebuilt lender picture token).
    bool              borrow_edge_moved{ false };
    TargetLenderFacts lender{};
};

/**
 * @brief The pure answer to one target request: a plan, or a refusal cause and the conditions it passed.
 *
 * @details
 * - `cleared_causes` is a bitmask of `TargetRefusalCause` conditions that did not hold at this call; the table re-arms
 *   those episodes without a second validation pass.
 * - `keeps_own_picture` says whether a rebuild would still leave this record an attachable depth picture; the table
 *   scans live borrowers only when a rebuild would stop lending.
 */
struct TargetPolicyAnswer {
    bool              refused{ false };
    TargetRefusal     refusal{};
    TargetAction      action{ TargetAction::None };
    RepairReason      reason{ RepairReason::None };
    std::uint32_t     cleared_causes{ 0 };
    bool              keeps_own_picture{ true };
};

/**
 * @brief Reads @p target's declaration into @p request, reusing the request's vector capacity.
 *
 * @param target  The host's target (borrowed for the call).
 * @param request The reusable request value to overwrite.
 */
void extractTargetRequest(const vn::graphics::RenderTarget& target, TargetRequest& request) noexcept;

/**
 * @brief Validates @p request against the immutable device @p facts and plans the action over current state.
 *
 * @details
 * - Pure over values: no Vulkan call, no lock, no report sink and no allocation on a passing request. The first
 *   failing condition answers a @ref TargetRefusal and the conditions before it are in `cleared_causes`; the table
 *   owns episodes, diagnostics and the live-borrower scan.
 * - `current_desc` may be null when the table holds no record for the target yet; `current_built` says whether an
 *   existing record actually has attachments.
 *
 * @param request       The extracted request.
 * @param facts         The session's immutable device facts.
 * @param current_desc  The existing record's description, or null.
 * @param current_built Whether the existing record's attachments are built.
 * @return The plan or refusal.
 */
[[nodiscard]] TargetPolicyAnswer evaluateTargetRequest(const TargetRequest& request,
                                                       const DeviceFacts&   facts,
                                                       const TargetDesc*    current_desc,
                                                       bool                 current_built) noexcept;

VN_BACKEND_VK_NS_END
