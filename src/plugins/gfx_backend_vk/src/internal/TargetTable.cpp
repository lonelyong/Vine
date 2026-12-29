#include <vine/backend_vk/internal/TargetTable.hpp>

#include <vine/backend_vk/internal/DeviceFacts.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <vine/backend_vk/internal/SampleCounts.hpp>

VN_BACKEND_VK_NS_BEGIN

using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticLimit;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::ReportOnce;

namespace
{

/**
 * @brief Builds a diagnostic about ONE target: severity, category, stable code, the target's name and (when it
 *        applies) the limit it exceeded.
 *
 * @details
 * - WHY A HELPER: a target refusal is the same five facts at six sites, and the `subject` (the target's name) is what
 *   a host badges on - it must not be forgotten at one of them (see `RenderDiagnostic`).
 * - THE CODE IS THE STABLE HALF: `message` may be reworded, `code` may not (`scripts/diagnostic_codes.txt` is the
 *   registry both directions are checked against).
 *
 * @param target   The target the report is about (its name becomes the subject).
 * @param severity How bad it is.
 * @param category The coarse class.
 * @param code     The stable identifier of the cause.
 * @param message  The human sentence (with the numbers in it).
 * @param limit    The requested/supported pair, when the report is about a device limit.
 * @return The diagnostic, ready to hand to the table's report callback.
 */
vn::graphics::RenderDiagnostic targetDiagnostic(const vn::graphics::RenderTarget&            target,
                                                const vn::graphics::DiagnosticSeverity        severity,
                                                const vn::graphics::DiagnosticCategory        category,
                                                const char8_t*                                code,
                                                vn::String                                    message,
                                                std::optional<vn::graphics::DiagnosticLimit>  limit = std::nullopt)
{
    vn::graphics::RenderDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.category = category;
    diagnostic.code     = vn::String(code);
    diagnostic.message  = std::move(message);
    diagnostic.subject  = target.name();
    diagnostic.limit    = limit;
    return diagnostic;
}

/**
 * @brief Builds the report one target refusal makes and puts it in @p pending: once per episode, for the caller to
 *        speak AFTER the table's lock is released.
 *
 * @details
 * - ONE RULE FOR EVERY REFUSAL (`G1` / `G6`): whether the episode still needs reporting (`ReportOnce::shouldReport`) and
 *   the sink the report goes to (`TargetTable::Report`) are checked here, once, so no refusal site in `ensureLocked`
 *   can forget the episode gate or hand the sink an uncoded diagnostic.
 * - THE SENTENCE IS BUILT ONLY WHEN IT IS REPORTED: @p sentence is called after the episode gate, so a refused target
 *   named every frame builds no string once its episode has closed.
 * - EMPTY SINK IS SILENT, THE EPISODE STILL ENDS: a table opened with no report callback (a claim-only test consumes
 *   the episode exactly as a call with a sink would).
 * - IT DOES NOT CALL THE SINK: `ensure` holds `map_mutex_` while it runs, and a host report route may call back into
 *   the device (a `peek`, a `release`) - the sink runs after that lock is released, so the re-entry cannot deadlock.
 *
 * @tparam Sentence Callable returning the failure sentence (a `vn::String`); called only when the report is made.
 * @param episode  The refusal's episode (see `ReportOnce`).
 * @param sink     The table's report callback (may be empty).
 * @param target   The target the report is about (its name becomes the subject).
 * @param severity How bad it is.
 * @param category The coarse class.
 * @param code     The stable identifier of the cause.
 * @param sentence Builds the human sentence (with the numbers in it).
 * @param pending  Receives the diagnostic when this refusal reports, or is left unchanged.
 * @param limit    The requested / supported pair, when the report is about a device limit.
 */
template <typename Sentence>
void refuseTarget(ReportOnce&                       episode,
                  const std::function<void(const vn::graphics::RenderDiagnostic&)>& sink,
                  const vn::graphics::RenderTarget& target,
                  const DiagnosticSeverity          severity,
                  const DiagnosticCategory          category,
                  const char8_t*                    code,
                  Sentence&&                        sentence,
                  std::optional<vn::graphics::RenderDiagnostic>& pending,
                  const std::optional<DiagnosticLimit> limit = std::nullopt)
{
    if (!episode.shouldReport() || !sink) {
        return;
    }
    // THE SINK IS THE CALLER'S TO INVOKE AFTER THE TABLE'S LOCK IS RELEASED (see TargetTable::ensure): a host report
    // route may call back into the device (a release, a peek), and a callback made under map_mutex_ would deadlock it.
    pending = targetDiagnostic(target, severity, category, code, sentence(), limit);
}

} // namespace

TargetTable::Claims::Claims() noexcept = default;

TargetTable::Claims::Claims(TargetTable& table, const FrameDriverId driver) noexcept
  : table_(&table)
  , driver_(driver)
{
}

TargetTable::Claims::Claims(Claims&& other) noexcept
  : table_(other.table_)
  , driver_(other.driver_)
  , held_(std::move(other.held_))
{
    other.table_  = nullptr;
    other.driver_ = 0;
}

TargetTable::Claims& TargetTable::Claims::operator=(Claims&& other) noexcept
{
    if (this != &other) {
        releaseAll();
        table_        = other.table_;
        driver_       = other.driver_;
        held_         = std::move(other.held_);
        other.table_  = nullptr;
        other.driver_ = 0;
    }
    return *this;
}

TargetTable::Claims::~Claims()
{
    // P3'S ONE RELEASE POINT: a frame's many early returns all end here, so no path can keep a target claimed past its
    // frame - the one that does would hold it until the process exits, with the other driver skipping every pass.
    releaseAll();
}

void TargetTable::Claims::open(TargetTable& table, const FrameDriverId driver) noexcept
{
    releaseAll();
    table_  = &table;
    driver_ = driver;
}

bool TargetTable::Claims::claim(const Target target)
{
    if (table_ == nullptr || !table_->tryClaim(target, driver_)) {
        return false;
    }
    if (std::find(held_.begin(), held_.end(), target) == held_.end()) {
        held_.push_back(target);
    }
    return true;
}

void TargetTable::Claims::release(const Target target) noexcept
{
    if (table_ == nullptr) {
        return;
    }
    table_->releaseOne(target, driver_);
    held_.erase(std::remove(held_.begin(), held_.end(), target), held_.end());
}

std::size_t TargetTable::Claims::size() const noexcept
{
    return held_.size();
}

TargetTable::Claims::operator bool() const noexcept
{
    return !held_.empty();
}

void TargetTable::Claims::releaseAll() noexcept
{
    if (table_ != nullptr) {
        for (const Target target : held_) {
            table_->releaseOne(target, driver_);
        }
    }
    held_.clear();
    table_  = nullptr;
    driver_ = 0;
}

TargetTable::~TargetTable()
{
    // The books die with the object. The RECORDS are not destroyed here: destroying Vulkan objects needs a device and
    // a pool, so teardown is `drain()` (the device idles, then calls destroyTarget on each record) - a destructor that
    // silently dropped them would leak every image of a session that forgot to.
    holders_.clear();
}

void TargetTable::open(const Device device, const DeviceFacts& facts, Report report, Park park)
{
    device_ = device;
    facts_  = &facts;
    report_ = std::move(report);
    park_   = std::move(park);
    // A NEW SESSION SAYS NOTHING IT SAID BEFORE: every build refusal is an episode of THIS session.
    episodes_.rearmAll();
}

void TargetTable::close() noexcept
{
    device_ = Device{};
    facts_  = nullptr;
    report_ = {};
    park_   = {};
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    holders_.clear();
}

std::shared_ptr<TargetObjects> TargetTable::ensure(const vn::graphics::RenderTarget& target, std::shared_ptr<TargetObjects>* const lender_out)
{
    if (lender_out != nullptr) {
        lender_out->reset();
    }
    Report                                         sink;
    std::optional<vn::graphics::RenderDiagnostic> pending;
    std::vector<MemoryRefusalReport>              memory_reports;
    MemoryAllocator*                              allocator = nullptr;
    std::shared_ptr<TargetObjects>                result;
    {
        const std::lock_guard<std::mutex> map_held(map_mutex_);
        sink      = report_;
        allocator = device_.allocator;
        // A BUILD'S ALLOCATION REPORTS ARE CAPTURED AND DELIVERED AFTER THE MAP LOCK IS RELEASED: an
        // allocation refusal reaches the host sink synchronously, and a sink that asks the table anything (`peek` /
        // `release`) must not deadlock on this non-recursive lock. Target-table refusals already travel through
        // `pending` for the same reason.
        std::optional<MemoryFailureBatch> capture;
        if (allocator != nullptr) {
            capture.emplace(memory_reports);
        }
        result = ensureLocked(target, sink, pending, lender_out);
    }
    if (allocator != nullptr) {
        for (const MemoryRefusalReport& report : memory_reports) {
            allocator->deliverFailure(report);
        }
    }
    if (pending.has_value() && sink) {
        sink(*pending);
    }
    return result;
}

std::shared_ptr<TargetObjects> TargetTable::ensureLocked(const vn::graphics::RenderTarget&              target,
                                                         const Report&                                  sink,
                                                         std::optional<vn::graphics::RenderDiagnostic>& pending,
                                                         std::shared_ptr<TargetObjects>* const          lender_out)
{
    if (device_.table == nullptr || device_.allocator == nullptr || device_.device == VK_NULL_HANDLE) {
        // NO SESSION: nothing can be built. A frame never reaches here (its driver checks `initialized()` first), so
        // this is the answer a caller gets instead of a build against null handles.
        return nullptr;
    }
    // WHAT THE HOST'S OBJECT ASKS FOR, in the value `planTarget` compares: an extent plus the attachment-set
    // compatibility - the engine's formats AND the device spelling only this backend can fill (see
    // RenderPassCompatibility). The scratch keeps its vectors' capacity: `ensure` runs once per claimed pass per
    // frame, and rebuilding two small vectors there was a steady frame's allocation for a value that lives one call.
    TargetDesc& wanted = wanted_scratch_;
    wanted.width       = target.width();
    wanted.height      = target.height();
    wanted.shape.color_formats.clear();
    wanted.shape.device_color_formats.clear();
    for (int index = 0; index < target.colorCount(); ++index) {
        const std::optional<vn::graphics::RenderTarget::ColorFormat> format = target.colorFormat(index);
        wanted.shape.color_formats.push_back(*format);
        wanted.shape.device_color_formats.push_back(
            DeviceFormat{ static_cast<std::uint32_t>(colorFormatOf(*format)) });
    }
    wanted.shape.depth_format = std::nullopt;
    wanted.shape.device_depth_format = DeviceFormat{};
    if (const std::optional<vn::graphics::RenderTarget::DepthFormat> depth = target.depthFormat()) {
        wanted.shape.depth_format        = *depth;
        wanted.shape.device_depth_format = DeviceFormat{ static_cast<std::uint32_t>(depthFormatOf(*depth)) };
    }
    // WHETHER ANYBODY MAY READ THE DEPTH IS THE HOST'S STATEMENT, and it travels with the shape because it decides which
    // IMAGES exist: a multisampled target whose depth is read owns a single-sample picture (the resolve), one that is
    // never read owns only its sample buffer. This is the field that keeps a picture drawn for humans from asking for
    // a feature it does not use (see the depth-resolve refusal below and BuiltinPipelineDesc::samples).
    wanted.sampled_depth = target.hasDepth() && target.isDepthPromoted();
    if (wanted.width > 0 && wanted.height > 0) {
        // A USABLE EXTENT EXISTS: the "unusable extent" episode is over (see ReportOnce). It is a different fact from
        // the sample-count refusals below, so it has an episode of its own.
        episodes_[BuildCause::SizeUnknown].rearm();
        // A DECLARATION ABOVE THE DEVICE'S CEILING IS NOT A TARGET (`G4`): an attachment is an image, the
        // rendering instance covers an extent and a viewport, and the DEVICE's answer for all three is one number
        // (`Capabilities::limits.max_target_extent`, the smallest of them). A larger declaration is refused here,
        // once per episode, instead of reaching `vkCreateImage` as an invalid extent whose failure shape is the
        // driver's (and whose report would blame the memory).
        const std::uint32_t widest_extent =
            static_cast<std::uint32_t>(wanted.width > wanted.height ? wanted.width : wanted.height);
        if (widest_extent > facts_->max_target_extent) {
            refuseTarget(episodes_[BuildCause::Extent], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::TargetBuildFailed,
                         u8"vk.target.extent_above_limit",
                         [&] {
                             return vn::String(u8"vk: a target asks for ") + vn::String::number(wanted.width) + u8"x" +
                                    vn::String::number(wanted.height) + u8" pixels, above what this device allows (up to " +
                                    vn::String::number(facts_->max_target_extent) +
                                    u8" in either dimension; see Capabilities::limits.max_target_extent); it was not built";
                         }, pending, DiagnosticLimit{ widest_extent, facts_->max_target_extent });
            return nullptr;
        }
        episodes_[BuildCause::Extent].rearm(); // a declaration inside the limit: the episode is over
    }
    // A COUNT IS A COUNT (see ADR-2026-11-14-sample-count-refused-not-lowered): the target states the number of
    // samples it is drawn with, and `wanted.shape.samples` is that number - never another one. A count this device
    // cannot build (above its limit, or not a power of two) REFUSES the target: one warning naming the request and
    // the limit, nothing created, nothing drawn into it, and `readColorImage` answering NotReady. Lowering it would
    // leave `RenderTarget::samples()` saying a number the images are not drawn with, which no value in this shape can
    // express.
    const std::uint32_t requested_samples = target.samples() == 0U ? 1U : target.samples();
    const std::uint32_t largest_samples   = largestSampleCount(facts_->supported_sample_counts);
    if (!ensureBuildableSamples(requested_samples, facts_->supported_sample_counts)) {
        // The two reasons a count is unbuildable are said as the difference they are: a request past the limit,
        // and a number that is not a sample count at all. Both carry the pair a host acts on (requested vs
        // offered) and their own code, so the two are distinguishable without reading the sentence.
        const bool above = requested_samples > largest_samples;
        refuseTarget(episodes_[BuildCause::Samples], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                     above ? u8"vk.target.samples_above_limit" : u8"vk.target.samples_not_a_count",
                     [&] {
                         const vn::String request =
                             vn::String(u8"vk: a target asks for ") + vn::String::number(requested_samples) + u8" samples per pixel";
                         return above ? request + u8", above what this device offers (up to " + vn::String::number(largest_samples) +
                                            u8"; see Capabilities::limits.max_samples)"
                                      : request + u8", which is not a sample count this device offers (the counts are powers of two, up to " +
                                            vn::String::number(largest_samples) + u8"; see Capabilities::limits.max_samples)";
                     }, pending, DiagnosticLimit{ requested_samples, largest_samples });
        return nullptr;
    }
    episodes_[BuildCause::Samples].rearm(); // a target with a count this device builds: the episode is over
    wanted.shape.samples = requested_samples;
    // A MULTISAMPLED DEPTH IS RESOLVED ONLY WHEN SOMEBODY READS IT, and a device whose modes cannot resolve it refuses
    // exactly the combination that asks for the resolve (ADR-2026-11-14). `TargetDesc::sampled_depth` is that request:
    // the target owns a single-sample picture (the resolve, `sample0`, so multisampling cannot change the depth a later
    // pass tests against) only when a shader may sample it - a picture nobody reads keeps its sample buffer and needs no
    // feature, no resolve image and no resolve at the end of a pass. `Limits::depth_resolve_supported` is the device's
    // own answer (`supportedDepthResolveModes`); a device without that mode genuinely cannot serve the READABLE shape:
    // nothing is created, nothing is drawn, and `readColorImage` answers NotReady.
    if (requested_samples > 1U && wanted.sampled_depth && !facts_->depth_resolve_supported) {
        refuseTarget(episodes_[BuildCause::SamplesDepth], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                     u8"vk.target.multisampled_depth_unsupported",
                     [&] {
                         return vn::String(u8"vk: a target asks for ") + vn::String::number(requested_samples) +
                                u8" samples per pixel and a depth attachment it DECLARES READABLE; this device cannot "
                                u8"resolve a multisampled depth (its supportedDepthResolveModes does not include sample0), so the "
                                u8"target is refused (see Capabilities::limits.max_samples, or declare the depth unread "
                                u8"with RenderTarget::setDepthPromotion(false))";
                     }, pending, DiagnosticLimit{ requested_samples, 1U });
        return nullptr;
    }
    episodes_[BuildCause::SamplesDepth].rearm(); // a depth-attached target this device can resolve: the episode is over

    // A BORROWED DEPTH (RenderTarget::shareDepth): this target draws against ANOTHER target's depth image instead of
    // owning one, which is what makes "the composite tests against the G-buffer's depth" a composition rather than
    // two copies of one picture. Three facts are the host's to satisfy, and each refusal is its own episode because
    // each has a different repair:
    //  - a MULTISAMPLED target cannot borrow: one image cannot be a multi-sample attachment for one pass and a
    //    single-sample picture for another (the SDK says every backend refuses that combination);
    //  - the LENDER is a target THIS device has built and that has a depth - the SDK's ordering rule (the lender
    //    renders earlier in the frame) is what makes that true, and a frame that breaks it is wiring, not a capability;
    //  - both targets are EQUALLY SIZED: the lender's picture is attached as the borrower's depth at its extent.
    const vn::graphics::RenderTarget* lender        = target.depthSource();
    std::shared_ptr<TargetObjects>    lender_record{};
    VkImageView                       lender_view   = VK_NULL_HANDLE;
    ResourceToken                     lender_token{};
    if (lender != nullptr) {
        // A TARGET CANNOT BORROW ITSELF: the edge would point a record at itself, making `built()` recurse
        // until the stack overflows and leaking the record through its own share.
        if (lender == &target) {
            refuseTarget(episodes_[BuildCause::BorrowSource], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                         u8"vk.target.borrow_source_missing",
                         [] {
                             return vn::String(u8"vk: a target cannot borrow its own depth; a shared depth must belong to "
                                               u8"another target that renders earlier (see RenderTarget::shareDepth)");
                         }, pending);
            return nullptr;
        }
        if (requested_samples > 1U) {
            refuseTarget(episodes_[BuildCause::BorrowSamples], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                         u8"vk.target.borrow_multisampled",
                         [&] {
                             return vn::String(u8"vk: a target asks for ") + vn::String::number(requested_samples) +
                                    u8" samples per pixel and borrows its depth (RenderTarget::shareDepth); one depth image "
                                    u8"cannot be a multi-sample attachment for one pass and a single-sample picture for another";
                         }, pending, DiagnosticLimit{ requested_samples, 1U });
            return nullptr;
        }
        episodes_[BuildCause::BorrowSamples].rearm(); // a single-sample borrower: the episode is over
        const auto source = targets_.find(lender);
        if (source == targets_.end() || source->second == nullptr || !source->second->built() || !source->second->hasDepth()) {
            refuseTarget(
                episodes_[BuildCause::BorrowSource], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                u8"vk.target.borrow_source_missing",
                [] {
                    return vn::String(u8"vk: a target borrows its depth from a target this device has not built (or one with no "
                                      u8"depth attachment); the lender must render earlier in the same frame (see "
                                      u8"RenderTarget::shareDepth)");
                }, pending);
            return nullptr;
        }
        episodes_[BuildCause::BorrowSource].rearm(); // the lender is built here: the episode is over
        lender_record = source->second;
        lender_view   = lender_record->depthPictureView();
        lender_token  = lender_record->depthPictureViewToken();
        // A LENDER HANDS OUT ITS DEPTH PICTURE, and a multisampled depth nobody declared readable has none, nor does a
        // lender that borrows its own depth in turn: either way it cannot supply the single-sample picture this target
        // attaches.
        if (lender_record->borrowsDepth() || !lender_record->hasDepthPicture() || lender_view == VK_NULL_HANDLE) {
            refuseTarget(
                episodes_[BuildCause::BorrowUnreadable], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                u8"vk.target.borrow_source_unreadable",
                [&lender_record] {
                    return lender_record->borrowsDepth()
                               ? vn::String(u8"vk: a target borrows the depth of a target that borrows its depth in turn, so "
                                            u8"the lender owns no single-sample picture to attach (a borrow chain is not a "
                                            u8"shared image)")
                               : vn::String(u8"vk: a target borrows the depth of a multisampled target that declares its depth "
                                            u8"unread, so the lender owns no single-sample picture to attach (see "
                                            u8"RenderTarget::setDepthPromotion)");
                }, pending);
            return nullptr;
        }
        episodes_[BuildCause::BorrowUnreadable].rearm(); // a lender with a picture: the episode is over
        // THE EXTENT IS THE BUILT LENDER'S: the host's current declaration may already have moved while the
        // lender's images still have the old size until the lender is rebuilt.
        if (lender_record->width() != target.width() || lender_record->height() != target.height()) {
            refuseTarget(episodes_[BuildCause::BorrowExtent], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                         u8"vk.target.borrow_extent_mismatch",
                         [&] {
                             return vn::String(u8"vk: a target borrows the depth of a differently sized target (") +
                                    vn::String::number(lender_record->width()) + u8"x" + vn::String::number(lender_record->height()) + u8" against " +
                                    vn::String::number(target.width()) + u8"x" + vn::String::number(target.height()) +
                                    u8"; a shared depth has one extent";
                         }, pending);
            return nullptr;
        }
        episodes_[BuildCause::BorrowExtent].rearm(); // equally sized: the episode is over
        // THE LENDER'S RECORD IS WHAT THE BORROWER NAMES, not a copy of its handles: the picture, its view and the
        // layout that image is in all belong to that record (one image, one record), and the frame keeps the lender
        // strong while it attaches it (see TargetTable::ensure's lender_out and PassTarget). `lender_view` is the
        // snapshot `ensure` compares below.
        // THE LENDER'S DEPTH FORMAT IS WHAT THIS TARGET'S PASS IS BUILT WITH: the borrower's own declaration is not a
        // picture anyone has, and the shape states what the attachment IS - so a lender rebuilt at another format
        // rebuilds the borrower through `planTarget`'s own comparison.
        wanted.shape.depth_format        = lender_record->desc.shape.depth_format;
        wanted.shape.device_depth_format = lender_record->desc.shape.device_depth_format;
    }

    // A SHAPE WITH MORE COLOUR ATTACHMENTS THAN THE DEVICE (OR THE API) ALLOWS IS NOT A TARGET (`G4`): Vulkan only
    // GUARANTEES 4 colour attachments, and the API's 8 (`kMaxColorAttachments`) is the ceiling the recorder's stack
    // arrays are sized by - so the answer is the smaller of the device's own `maxColorAttachments` and that ceiling.
    // A device that offers 4 must refuse the 5..8 range instead of letting a pass reach `VkRenderingInfo` with a count
    // the driver refuses. Refused here, once per episode, so the pass naming it is skipped and no
    // half-target is built.
    const std::size_t color_ceiling = std::min<std::size_t>(facts_->max_color_attachments, kMaxColorAttachments);
    if (wanted.shape.device_color_formats.size() > color_ceiling) {
        refuseTarget(episodes_[BuildCause::TooManyColors], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::TargetBuildFailed,
                     u8"vk.target.too_many_colors",
                     [&] {
                         return vn::String(u8"vk: a target asks for ") +
                                vn::String::number(wanted.shape.device_color_formats.size()) +
                                u8" colour attachments, above what this device allows (up to " + vn::String::number(color_ceiling) +
                                u8"; see Capabilities::limits.max_color_attachments); it was not built";
                     }, pending, DiagnosticLimit{ static_cast<std::uint64_t>(wanted.shape.device_color_formats.size()),
                                      static_cast<std::uint64_t>(color_ceiling) });
        return nullptr;
    }
    episodes_[BuildCause::TooManyColors].rearm(); // a shape inside the limit: the episode is over

    // A COLOUR FORMAT THE DEVICE CANNOT BACK IS NOT A TARGET, and the answer is the DEVICE's (see
    // `buildableColorFormats`, read once at `open`). Every colour attachment is drawn into, sampled by a later pass and
    // copied by a readback, so a device that cannot back one of those uses would fail inside image or pipeline creation
    // with a message no host can act on - and a format this backend never attempts is a capability question, not a
    // guess about a spelling. Refused once per episode, naming the format.
    for (int index = 0; index < target.colorCount(); ++index) {
        const std::optional<vn::graphics::RenderTarget::ColorFormat> claimed = target.colorFormat(index);
        const vn::graphics::RenderTarget::ColorFormat                format  = *claimed;
        if ((facts_->buildable_color_formats & (1U << static_cast<std::uint32_t>(format))) != 0U) {
            continue;
        }
        refuseTarget(episodes_[BuildCause::ColorFormat], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::UnsupportedRequest,
                     u8"vk.target.color_format_unsupported",
                     [&] {
                         return vn::String(u8"vk: a target asks for a ") + vn::String::fromUtf8(colorFormatName(format)) +
                                u8" colour attachment, which this device cannot draw into, sample and copy back (see "
                                u8"RenderTarget::ColorFormat); the target was not built";
                     }, pending);
        return nullptr;
    }
    episodes_[BuildCause::ColorFormat].rearm(); // every colour format is one this device backs: the episode is over

    const auto [entry, inserted] = targets_.try_emplace(&target);
    (void)inserted;
    if (entry->second == nullptr) {
        entry->second = std::make_shared<TargetObjects>();
    }
    TargetObjects& images = *entry->second;
    // THE FRAME THAT CLAIMED THIS BORROWER KEEPS THE LENDER STRONG (see ensure's lender_out and PassTarget), while
    // the table's target record only observes it weakly: releasing the lender must not be pinned forever
    // by a borrower record nobody draws through any more. The out-parameter is written only on a non-null answer.
    const auto answer = [&lender_out, &lender_record](std::shared_ptr<TargetObjects> built) -> std::shared_ptr<TargetObjects> {
        if (built != nullptr && lender_out != nullptr) {
            *lender_out = lender_record;
        }
        return built;
    };

    TargetDecision decision = planTarget(images.desc, images.built(), wanted);
    // THE BORROW EDGE IS PART OF WHAT WAS BUILT even though `planTarget` does not compare it: it is not a property of
    // the shape but a relationship to another record, so a target that started or stopped borrowing - or that borrows
    // a lender whose depth picture was rebuilt - has a different attachment set to build. A target with no usable extent
    // still decides first, as always. An expired weak observation counts as a changed edge even when the record's
    // `built()` is false, so a rebuilt lender is attached again instead of being treated as unchanged.
    const bool borrow_moved = images.borrowsDepth() != (lender != nullptr) ||
                              (lender != nullptr && (images.depth_lender.lock() != lender_record ||
                                                     images.borrowed_depth_view != lender_view ||
                                                     images.borrowed_depth_token != lender_token));
    if (borrow_moved && !(decision.action == TargetAction::Repair && decision.reason == RepairReason::SizeUnknown)) {
        decision.action = TargetAction::Rebuild;
        decision.reason = RepairReason::None;
    }
    // A LIVE BORROW EDGE NAMES THIS RECORD'S OWN DEPTH PICTURE, so a rebuild of the lender must keep one: becoming a
    // borrower of C (B.built() true through C while B.depthPictureView() is null for A), dropping the depth, or
    // declaring a multisampled depth unread would leave A attaching nothing and writing the wrong record's layout.
    // The edge is already the one answer to "who lends this record", so the reverse question is answered by reading
    // the live records' edges under this map lock; no second book can drift. Only a rebuild that would stop lending
    // pays the scan.
    const bool keeps_own_picture = lender == nullptr &&
                                   wanted.shape.device_depth_format.code != DeviceFormat::kUndefined &&
                                   (requested_samples <= 1U || wanted.sampled_depth);
    if (decision.action == TargetAction::Rebuild && !keeps_own_picture) {
        const TargetObjects* const self = entry->second.get();
        const bool lent = std::any_of(targets_.begin(), targets_.end(), [self](const auto& item) {
            const std::shared_ptr<TargetObjects>& record = item.second;
            return record != nullptr && record.get() != self && record->borrowsDepth() &&
                   record->depth_lender.lock().get() == self;
        });
        if (lent) {
            refuseTarget(episodes_[BuildCause::BorrowSourceInUse], sink, target, DiagnosticSeverity::Warning,
                         DiagnosticCategory::UnsupportedRequest, u8"vk.target.borrow_source_in_use",
                         [] {
                             return vn::String(u8"vk: a target that another target borrows its depth from cannot become a "
                                               u8"borrower or rebuild without its own depth picture to lend; drop the "
                                               u8"borrower's shareDepth first (a borrow chain is not a shared image)");
                         }, pending);
            return nullptr;
        }
    }
    episodes_[BuildCause::BorrowSourceInUse].rearm(); // the refusal ended: no rebuild is dropping the picture it lends
    switch (decision.action) {
    case TargetAction::None: return answer(entry->second);
    case TargetAction::Repair:
        refuseTarget(episodes_[BuildCause::SizeUnknown], sink, target, DiagnosticSeverity::Warning, DiagnosticCategory::TargetBuildFailed,
                     u8"vk.target.size_unknown",
                     [] { return vn::String(u8"vk: a target with an unusable extent (0 in a dimension) was left unbuilt"); }, pending);
        return nullptr;
    case TargetAction::ResizeInPlace:
        images.desc = wanted;
        if (!resizeTarget(*device_.table, device_.device, *device_.allocator, images, device_.tokens)) {
            refuseTarget(episodes_[BuildCause::ResizeFailed], sink, target, DiagnosticSeverity::Error, DiagnosticCategory::TargetBuildFailed,
                         u8"vk.target.resize_failed",
                         [] { return vn::String(u8"vk: the target's attachments could not be rebuilt at the new extent (see the memory report)"); },
                         pending);
            return nullptr;
        }
        episodes_[BuildCause::ResizeFailed].rearm(); // the attachments exist at the new extent: the condition is over
        return answer(entry->second);
    case TargetAction::Rebuild:
        // The shape changed: the attachments are rebuilt; pipelines are keyed by compatibility, so the ones built for
        // the old shape are simply never asked for again (and a resize, which keeps the shape, reuses them - see
        // ContentPrograms).
        destroyTarget(*device_.table, device_.device, *device_.allocator, images);
        images.desc                = wanted;
        images.depth_borrowed      = lender != nullptr;
        images.depth_lender        = lender_record;
        images.borrowed_depth_view = lender_view;
        images.borrowed_depth_token = lender_token;
        images.borrowed_depth_view = lender_view;
        if (!buildTarget(*device_.table, device_.device, *device_.allocator, images, device_.tokens)) {
            refuseTarget(episodes_[BuildCause::BuildFailed], sink, target, DiagnosticSeverity::Error, DiagnosticCategory::TargetBuildFailed,
                         u8"vk.target.build_failed",
                         [] { return vn::String(u8"vk: the off-screen target's attachments could not be built (see the memory report)"); },
                         pending);
            return nullptr;
        }
        episodes_[BuildCause::BuildFailed].rearm(); // the attachments exist: the condition is over
        return answer(entry->second);
    }
    return nullptr;
}

std::shared_ptr<TargetObjects> TargetTable::lookup(const Target target) const noexcept
{
    const std::lock_guard<std::mutex> map_held(map_mutex_);
    const auto                        found = targets_.find(target);
    if (found == targets_.end()) {
        return nullptr;
    }
    return found->second;
}

TargetTable::Peek TargetTable::peek(const Target target) const
{
    // THE LOCK EVERY WRITER TAKES: `ensure` holds it across a whole build or resize, and `release` / `drain` erase
    // under it - so what is read here is ONE state, never a half-rebuilt record, and never a record the table has
    // already handed to the park (the map is how a record is found at all). `fresh` is the one field a frame body
    // writes without this lock; it is atomic, and a value one pass old is a legal answer (see Peek).
    const std::lock_guard<std::mutex> map_held(map_mutex_);
    const auto                        found = targets_.find(target);
    if (found == targets_.end() || found->second == nullptr || !found->second->built()) {
        return Peek{};
    }
    const TargetObjects& images = *found->second;
    Peek                 peek;
    peek.built          = true;
    peek.fresh          = images.fresh.load(std::memory_order_relaxed);
    peek.sampled_depth  = images.desc.sampled_depth;
    peek.borrowed_depth = images.borrowsDepth();
    peek.shape          = images.desc.shape;
    return peek;
}

bool TargetTable::release(const Target target)
{
    std::shared_ptr<TargetObjects> doomed;
    {
        const std::lock_guard<std::mutex> map_held(map_mutex_);
        const auto                        found = targets_.find(target);
        if (found == targets_.end()) {
            return false; // never built, or already released: the host's statement is already true
        }
        doomed = std::move(found->second);
        targets_.erase(found);
    }
    if (doomed != nullptr) {
        if (park_) {
            park_(std::move(doomed));
        }
        else if (device_.table != nullptr && device_.allocator != nullptr) {
            // NO PARK: the table has no submission timeline to date the release against, so the record is destroyed
            // now - the contract's "empty means destroy at release". Dropping the share alone would leak every image,
            // view and pool slice the record owns (see TargetObjects).
            destroyTarget(*device_.table, device_.device, *device_.allocator, *doomed);
        }
    }
    return true;
}

std::vector<std::shared_ptr<TargetObjects>> TargetTable::drain() noexcept
{
    std::vector<std::shared_ptr<TargetObjects>> out;
    {
        const std::lock_guard<std::mutex> map_held(map_mutex_);
        out.reserve(targets_.size());
        for (auto& [identity, images] : targets_) {
            (void)identity;
            out.push_back(std::move(images));
        }
        targets_.clear();
    }
    {
        const std::lock_guard<std::mutex> claims_held(claims_mutex_);
        holders_.clear();
    }
    return out;
}

TargetTable::Claims TargetTable::claim(const FrameDriverId driver)
{
    return Claims{ *this, driver };
}

std::optional<FrameDriverId> TargetTable::holderOf(const Target target) const
{
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    const auto                        found = holders_.find(target);
    if (found == holders_.end()) {
        return std::nullopt;
    }
    return found->second;
}

TargetTable::Numbers TargetTable::claimNumbers() const noexcept
{
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    Numbers                           out = numbers_;
    out.live                              = holders_.size();
    return out;
}

bool TargetTable::tryClaim(const Target target, const FrameDriverId driver) noexcept
{
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    const auto                        found = holders_.find(target);
    if (found == holders_.end()) {
        holders_.emplace(target, driver);
        ++numbers_.claimed;
        return true;
    }
    if (found->second == driver) {
        // THE HOLDER ASKING AGAIN: one driver, one lease (see the class note); a repeat is not a new claim.
        return true;
    }
    ++numbers_.refused;
    return false;
}

void TargetTable::releaseOne(const Target target, const FrameDriverId driver) noexcept
{
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    const auto                        found = holders_.find(target);
    if (found == holders_.end() || found->second != driver) {
        return; // not this driver's claim (already released, or cleared at teardown): nothing to do
    }
    holders_.erase(found);
    ++numbers_.released;
}

VN_BACKEND_VK_NS_END
