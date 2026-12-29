#include <vine/backend_vk/internal/TargetPolicy.hpp>

#include <algorithm>
#include <optional>

#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/SampleCounts.hpp>
#include <vine/backend_vk/internal/TargetObjects.hpp>

VN_BACKEND_VK_NS_BEGIN

void extractTargetRequest(const vn::graphics::RenderTarget& target, TargetRequest& request) noexcept
{
    TargetDesc& wanted    = request.wanted;
    wanted.width          = target.width();
    wanted.height         = target.height();
    wanted.shape.color_formats.clear();
    wanted.shape.device_color_formats.clear();
    for (int index = 0; index < target.colorCount(); ++index) {
        const std::optional<vn::graphics::RenderTarget::ColorFormat> format = target.colorFormat(index);
        wanted.shape.color_formats.push_back(*format);
        wanted.shape.device_color_formats.push_back(DeviceFormat{ static_cast<std::uint32_t>(colorFormatOf(*format)) });
    }
    wanted.shape.depth_format        = std::nullopt;
    wanted.shape.device_depth_format = DeviceFormat{};
    if (const std::optional<vn::graphics::RenderTarget::DepthFormat> depth = target.depthFormat()) {
        wanted.shape.depth_format        = *depth;
        wanted.shape.device_depth_format = DeviceFormat{ static_cast<std::uint32_t>(depthFormatOf(*depth)) };
    }
    wanted.shape.samples = target.samples() == 0U ? 1U : target.samples();
    wanted.sampled_depth = target.hasDepth() && target.isDepthPromoted();
    request.borrow_edge_moved = false;
    request.lender            = TargetLenderFacts{};
}

TargetPolicyAnswer evaluateTargetRequest(const TargetRequest& request,
                                         const DeviceFacts&   facts,
                                         const TargetDesc*    current_desc,
                                         const bool           current_built) noexcept
{
    TargetPolicyAnswer answer;
    const TargetDesc&  wanted = request.wanted;
    auto               clear  = [&answer](const TargetRefusalCause cause) {
        answer.cleared_causes |= targetCauseBit(cause);
    };
    auto refuse = [&answer](const TargetRefusalCause cause,
                            const std::optional<vn::graphics::DiagnosticLimit> limit = std::nullopt,
                            const std::optional<vn::graphics::RenderTarget::ColorFormat> format = std::nullopt) {
        answer.refused = true;
        answer.refusal = TargetRefusal{ cause, limit, format };
        return answer;
    };

    // A USABLE EXTENT EXISTS: the "unusable extent" episode is over. A declaration above the device ceiling is not a
    // target: refuse it before the driver sees an invalid extent.
    if (wanted.width > 0 && wanted.height > 0) {
        clear(TargetRefusalCause::SizeUnknown);
        const std::uint32_t widest_extent = static_cast<std::uint32_t>(wanted.width > wanted.height ? wanted.width : wanted.height);
        if (widest_extent > facts.max_target_extent) {
            return refuse(TargetRefusalCause::Extent, vn::graphics::DiagnosticLimit{ widest_extent, facts.max_target_extent });
        }
        clear(TargetRefusalCause::Extent);
    }

    // A COUNT IS A COUNT: the target states the number of samples it is drawn with, and an unsupported count refuses
    // the target rather than silently lowering it.
    const std::uint32_t requested_samples = wanted.shape.samples;
    const std::uint32_t largest_samples   = largestSampleCount(facts.supported_sample_counts);
    if (!ensureBuildableSamples(requested_samples, facts.supported_sample_counts)) {
        return refuse(TargetRefusalCause::Samples, vn::graphics::DiagnosticLimit{ requested_samples, largest_samples });
    }
    clear(TargetRefusalCause::Samples);

    // A multisampled depth is resolved only when declared readable, and only on a device whose resolve modes include
    // sample0.
    if (requested_samples > 1U && wanted.sampled_depth && !facts.depth_resolve_supported) {
        return refuse(TargetRefusalCause::SamplesDepth, vn::graphics::DiagnosticLimit{ requested_samples, 1U });
    }
    clear(TargetRefusalCause::SamplesDepth);

    // BORROWED DEPTH: self, multisampled, lender presence/depth, lender picture and equal extent are each their own
    // refusal because each has a different repair.
    if (request.lender.requested) {
        if (request.lender.is_self) {
            return refuse(TargetRefusalCause::BorrowSource);
        }
        if (requested_samples > 1U) {
            return refuse(TargetRefusalCause::BorrowSamples, vn::graphics::DiagnosticLimit{ requested_samples, 1U });
        }
        clear(TargetRefusalCause::BorrowSamples);
        if (!request.lender.built || !request.lender.has_depth) {
            return refuse(TargetRefusalCause::BorrowSource);
        }
        clear(TargetRefusalCause::BorrowSource);
        if (request.lender.borrows_depth || !request.lender.has_picture || !request.lender.picture_view_valid) {
            return refuse(TargetRefusalCause::BorrowUnreadable);
        }
        clear(TargetRefusalCause::BorrowUnreadable);
        if (request.lender.width != wanted.width || request.lender.height != wanted.height) {
            return refuse(TargetRefusalCause::BorrowExtent);
        }
        clear(TargetRefusalCause::BorrowExtent);
    }

    // Attachments above both the device's own maxColorAttachments and the recorder's fixed stack ceiling are refused
    // here, once per episode, so no half-target is built.
    const std::size_t color_ceiling = std::min<std::size_t>(facts.max_color_attachments, kMaxColorAttachments);
    if (wanted.shape.device_color_formats.size() > color_ceiling) {
        return refuse(TargetRefusalCause::TooManyColors,
                      vn::graphics::DiagnosticLimit{ static_cast<std::uint64_t>(wanted.shape.device_color_formats.size()),
                                                     static_cast<std::uint64_t>(color_ceiling) });
    }
    clear(TargetRefusalCause::TooManyColors);

    // A colour format the device cannot draw into, sample and copy is refused by name.
    for (std::size_t index = 0; index < wanted.shape.color_formats.size(); ++index) {
        const vn::graphics::RenderTarget::ColorFormat format = wanted.shape.color_formats[index];
        if ((facts.buildable_color_formats & (1U << static_cast<std::uint32_t>(format))) != 0U) {
            continue;
        }
        return refuse(TargetRefusalCause::ColorFormat, std::nullopt, format);
    }
    clear(TargetRefusalCause::ColorFormat);

    const TargetDesc empty_desc{};
    const TargetDesc& current = current_desc != nullptr ? *current_desc : empty_desc;
    TargetDecision    decision = planTarget(current, current_built, wanted);
    if (request.borrow_edge_moved && !(decision.action == TargetAction::Repair && decision.reason == RepairReason::SizeUnknown)) {
        decision.action = TargetAction::Rebuild;
        decision.reason = RepairReason::None;
    }
    answer.action = decision.action;
    answer.reason = decision.reason;
    answer.keeps_own_picture =
      !request.lender.requested && wanted.shape.device_depth_format.code != DeviceFormat::kUndefined &&
      (requested_samples <= 1U || wanted.sampled_depth);
    return answer;
}

VN_BACKEND_VK_NS_END
