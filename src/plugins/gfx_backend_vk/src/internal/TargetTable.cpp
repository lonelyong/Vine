#include <vine/backend_vk/internal/TargetTable.hpp>

#include <vine/backend_vk/internal/DeviceFacts.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <vine/backend_vk/internal/SampleCounts.hpp>

VN_BACKEND_VK_NS_BEGIN

namespace
{

using vn::graphics::DiagnosticCategory;
using vn::graphics::DiagnosticLimit;
using vn::graphics::DiagnosticSeverity;
using vn::graphics::RenderDiagnostic;
using vn::graphics::RenderTarget;

/**
 * @brief Builds a diagnostic about ONE target: severity, category, stable code, subject, limit and lazy sentence.
 *
 * @param target  The target the report is about (its name becomes the subject).
 * @param request The validated request that carried the refused numbers.
 * @param facts   The immutable session facts the limit came from.
 * @param refusal The refusal cause and limit.
 * @return The diagnostic, ready to hand to the table's report callback.
 */
RenderDiagnostic targetDiagnostic(const RenderTarget& target,
                                  const TargetRequest& request,
                                  const DeviceFacts&   facts,
                                  const TargetRefusal& refusal)
{
    DiagnosticSeverity severity = DiagnosticSeverity::Warning;
    DiagnosticCategory category = DiagnosticCategory::UnsupportedRequest;
    const char8_t*     code     = u8"vk.target.size_unknown";
    vn::String         message;
    const TargetDesc&  wanted = request.wanted;
    switch (refusal.cause) {
    case TargetRefusalCause::SizeUnknown:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::TargetBuildFailed;
        code     = u8"vk.target.size_unknown";
        message  = vn::String(u8"vk: a target with an unusable extent (0 in a dimension) was left unbuilt");
        break;
    case TargetRefusalCause::Extent:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::TargetBuildFailed;
        code     = u8"vk.target.extent_above_limit";
        message  = vn::String(u8"vk: a target asks for ") + vn::String::number(wanted.width) + u8"x" +
                  vn::String::number(wanted.height) + u8" pixels, above what this device allows (up to " +
                  vn::String::number(facts.max_target_extent) +
                  u8" in either dimension; see Capabilities::limits.max_target_extent); it was not built";
        break;
    case TargetRefusalCause::Samples: {
        const std::uint32_t requested = wanted.shape.samples;
        const std::uint32_t largest   = largestSampleCount(facts.supported_sample_counts);
        const bool          above     = requested > largest;
        severity                      = DiagnosticSeverity::Warning;
        category                      = DiagnosticCategory::UnsupportedRequest;
        if (above) {
            code = u8"vk.target.samples_above_limit";
        }
        else {
            code = u8"vk.target.samples_not_a_count";
        }
        const vn::String ask = vn::String(u8"vk: a target asks for ") + vn::String::number(requested) +
                               u8" samples per pixel";
        message = above ? ask + u8", above what this device offers (up to " + vn::String::number(largest) +
                            u8"; see Capabilities::limits.max_samples)"
                        : ask + u8", which is not a sample count this device offers (the counts are powers of two, up to " +
                            vn::String::number(largest) + u8"; see Capabilities::limits.max_samples)";
        break;
    }
    case TargetRefusalCause::SamplesDepth:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.multisampled_depth_unsupported";
        message  = vn::String(u8"vk: a target asks for ") + vn::String::number(wanted.shape.samples) +
                  u8" samples per pixel and a depth attachment it DECLARES READABLE; this device cannot resolve a "
                  u8"multisampled depth (its supportedDepthResolveModes does not include sample0), so the target is "
                  u8"refused (see Capabilities::limits.max_samples, or declare the depth unread with "
                  u8"RenderTarget::setDepthPromotion(false))";
        break;
    case TargetRefusalCause::BorrowSamples:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.borrow_multisampled";
        message  = vn::String(u8"vk: a target asks for ") + vn::String::number(wanted.shape.samples) +
                  u8" samples per pixel and borrows its depth (RenderTarget::shareDepth); one depth image cannot be "
                  u8"a multi-sample attachment for one pass and a single-sample picture for another";
        break;
    case TargetRefusalCause::BorrowSource:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.borrow_source_missing";
        message  = request.lender.is_self
                     ? vn::String(u8"vk: a target cannot borrow its own depth; a shared depth must belong to another target "
                                   u8"that renders earlier (see RenderTarget::shareDepth)")
                     : vn::String(u8"vk: a target borrows its depth from a target this device has not built (or one with no "
                                   u8"depth attachment); the lender must render earlier in the same frame (see "
                                   u8"RenderTarget::shareDepth)");
        break;
    case TargetRefusalCause::BorrowUnreadable:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.borrow_source_unreadable";
        message  = request.lender.borrows_depth
                     ? vn::String(u8"vk: a target borrows the depth of a target that borrows its depth in turn, so the lender "
                                   u8"owns no single-sample picture to attach (a borrow chain is not a shared image)")
                     : vn::String(u8"vk: a target borrows the depth of a multisampled target that declares its depth unread, "
                                   u8"so the lender owns no single-sample picture to attach (see RenderTarget::setDepthPromotion)");
        break;
    case TargetRefusalCause::BorrowExtent:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.borrow_extent_mismatch";
        message  = vn::String(u8"vk: a target borrows the depth of a differently sized target (") +
                  vn::String::number(request.lender.width) + u8"x" + vn::String::number(request.lender.height) +
                  u8" against " + vn::String::number(wanted.width) + u8"x" + vn::String::number(wanted.height) +
                  u8"; a shared depth has one extent";
        break;
    case TargetRefusalCause::BorrowSourceInUse:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.borrow_source_in_use";
        message  = vn::String(u8"vk: a target that another target borrows its depth from cannot become a borrower or rebuild "
                              u8"without its own depth picture to lend; drop the borrower's shareDepth first (a borrow chain is "
                              u8"not a shared image)");
        break;
    case TargetRefusalCause::TooManyColors:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::TargetBuildFailed;
        code     = u8"vk.target.too_many_colors";
        message  = vn::String(u8"vk: a target asks for ") +
                  vn::String::number(wanted.shape.device_color_formats.size()) +
                  u8" colour attachments, above what this device allows (up to " +
                  vn::String::number(static_cast<std::uint64_t>(std::min<std::size_t>(facts.max_color_attachments, kMaxColorAttachments))) +
                  u8"; see Capabilities::limits.max_color_attachments); it was not built";
        break;
    case TargetRefusalCause::ColorFormat:
        severity = DiagnosticSeverity::Warning;
        category = DiagnosticCategory::UnsupportedRequest;
        code     = u8"vk.target.color_format_unsupported";
        message  = vn::String(u8"vk: a target asks for a ") +
                  vn::String::fromUtf8(colorFormatName(*refusal.color_format)) +
                  u8" colour attachment, which this device cannot draw into, sample and copy back (see "
                  u8"RenderTarget::ColorFormat); the target was not built";
        break;
    case TargetRefusalCause::ResizeFailed:
        severity = DiagnosticSeverity::Error;
        category = DiagnosticCategory::TargetBuildFailed;
        code     = u8"vk.target.resize_failed";
        message  = vn::String(u8"vk: the target's attachments could not be rebuilt at the new extent (see the memory report)");
        break;
    case TargetRefusalCause::BuildFailed:
        severity = DiagnosticSeverity::Error;
        category = DiagnosticCategory::TargetBuildFailed;
        code     = u8"vk.target.build_failed";
        message  = vn::String(u8"vk: the off-screen target's attachments could not be built (see the memory report)");
        break;
    case TargetRefusalCause::Count:
        break;
    }

    RenderDiagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.category = category;
    diagnostic.code     = vn::String(code);
    diagnostic.message  = std::move(message);
    diagnostic.subject  = target.name();
    diagnostic.limit    = refusal.limit;
    return diagnostic;
}

/**
 * @brief Emits one refusable target report through the cause-indexed episode set, lazily.
 *
 * @details
 * - The episode gate runs first and marks the episode consumed even when the sink is empty (the claim-only test path),
 *   exactly like every other refusal in this file. The sentence is built only when a report is actually handed out.
 * - Called under `map_mutex_`; it only records @p pending for delivery after the map lock is released.
 */
void reportRefusal(ReportEpisodes<TargetRefusalCause>& episodes,
                   const std::function<void(const RenderDiagnostic&)>& sink,
                   const RenderTarget&                     target,
                   const TargetRequest&                    request,
                   const DeviceFacts&                      facts,
                   const TargetRefusal&                    refusal,
                   std::optional<RenderDiagnostic>&        pending)
{
    if (!episodes[refusal.cause].shouldReport() || !sink) {
        return;
    }
    pending = targetDiagnostic(target, request, facts, refusal);
}

void rearmCleared(ReportEpisodes<TargetRefusalCause>& episodes, const std::uint32_t mask) noexcept
{
    for (std::size_t index = 0; index < ReportEpisodes<TargetRefusalCause>::kCount; ++index) {
        if ((mask & (std::uint32_t{ 1U } << index)) != 0U) {
            episodes[static_cast<TargetRefusalCause>(index)].rearm();
        }
    }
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
    if (table_ == nullptr) {
        return false;
    }
    if (const auto held = std::find(held_.begin(), held_.end(), target); held != held_.end()) {
        // A repeat by this driver: the table's answer is the same first claim, without a second held_ entry. If a
        // session boundary cleared the table and another driver now owns the target, drop this set's stale row.
        if (table_->tryClaim(target, driver_)) {
            return true;
        }
        held_.erase(held);
        return false;
    }
    // RECORD THE HOLD BEFORE TAKING THE CLAIM: if the vector allocation throws, the table was never touched; if the
    // table refuses or its map allocation throws, the recorded hold is removed, so a claim never exists untracked.
    held_.push_back(target);
    try {
        if (!table_->tryClaim(target, driver_)) {
            held_.pop_back();
            return false;
        }
    }
    catch (...) {
        held_.pop_back();
        throw;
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

    // EXTRACT ONCE: the reusable request owns the shape vectors (their capacity survives across calls). The
    // declaration is read before validation so the policy can answer from values alone.
    extractTargetRequest(target, request_scratch_);
    TargetRequest& request = request_scratch_;

    // THE LENDER IS READ UNDER THIS MAP LOCK into plain facts: the policy below never touches a handle or the map.
    const vn::graphics::RenderTarget* lender_target = target.depthSource();
    std::shared_ptr<TargetObjects>    lender_record{};
    ResourceToken                     lender_token{};
    if (lender_target != nullptr) {
        request.lender.requested = true;
        if (lender_target == &target) {
            request.lender.is_self = true;
        }
        else {
            const auto source = targets_.find(lender_target);
            if (source != targets_.end() && source->second != nullptr) {
                TargetObjects& record = *source->second;
                lender_record          = source->second;
                lender_token           = record.depthPictureViewToken();
                request.lender.built             = record.built();
                request.lender.has_depth         = record.hasDepth();
                request.lender.borrows_depth     = record.borrowsDepth();
                request.lender.has_picture       = record.hasDepthPicture();
                request.lender.picture_view_valid = record.depthPictureView() != VK_NULL_HANDLE;
                request.lender.width             = record.width();
                request.lender.height            = record.height();
                // A VALID LENDER'S DEPTH FORMAT IS WHAT THIS TARGET'S PASS IS BUILT WITH: the borrower's own
                // declaration is not a picture anyone has, and the shape states what the attachment IS.
                if (request.lender.built && request.lender.has_depth) {
                    request.wanted.shape.depth_format        = record.desc.shape.depth_format;
                    request.wanted.shape.device_depth_format = record.desc.shape.device_depth_format;
                }
            }
        }
    }

    // THE CURRENT RECORD, if any, without inserting an empty entry for a refused request.
    auto           target_row = targets_.find(&target);
    TargetObjects* existing   = target_row != targets_.end() ? target_row->second.get() : nullptr;
    const bool current_built = existing != nullptr && existing->built();
    if (existing != nullptr) {
        const bool now_borrows = lender_target != nullptr;
        bool       borrow_moved = existing->borrowsDepth() != now_borrows;
        if (!borrow_moved && now_borrows) {
            borrow_moved = !existing->borrowsFrom(lender_record.get()) || existing->borrowedDepthToken() != lender_token;
        }
        request.borrow_edge_moved = borrow_moved;
    }

    // PURE VALIDATION AND PLAN: no allocation on a passing request, no Vulkan call and no sink invocation.
    const TargetPolicyAnswer answer = evaluateTargetRequest(request, *facts_, existing != nullptr ? &existing->desc : nullptr, current_built);
    rearmCleared(episodes_, answer.cleared_causes);
    if (answer.refused) {
        reportRefusal(episodes_, sink, target, request, *facts_, answer.refusal, pending);
        return nullptr;
    }

    // A LIVE BORROW EDGE NAMES THIS RECORD'S OWN DEPTH PICTURE: a rebuild that would stop lending it is refused while
    // any live record borrows from it. Only a rebuild that would drop the picture pays the scan.
    if (answer.action == TargetAction::Rebuild && !answer.keeps_own_picture) {
        bool lent = false;
        if (existing != nullptr) {
            for (const auto& item : targets_) {
                const std::shared_ptr<TargetObjects>& record = item.second;
                if (record != nullptr && record.get() != existing && record->borrowsFrom(existing)) {
                    lent = true;
                    break;
                }
            }
        }
        if (lent) {
            const TargetRefusal refusal{ TargetRefusalCause::BorrowSourceInUse, std::nullopt, std::nullopt };
            reportRefusal(episodes_, sink, target, request, *facts_, refusal, pending);
            return nullptr;
        }
    }
    episodes_[TargetRefusalCause::BorrowSourceInUse].rearm();

    // A REPAIR CHANGES NO GPU OBJECT AND MUST NOT INSERT A ROW: a refused zero-extent target used to leave an empty
    // record in the map, so `lookup` found an unbuilt row and `release` answered true for a target never built.
    if (answer.action == TargetAction::Repair) {
        const TargetRefusal refusal{ TargetRefusalCause::SizeUnknown, std::nullopt, std::nullopt };
        reportRefusal(episodes_, sink, target, request, *facts_, refusal, pending);
        return nullptr;
    }

    // THE ROW IS CREATED ONLY ONCE THE REQUEST IS ACCEPTED, and the record is built BEFORE the map insert: an
    // allocation failure building `TargetObjects` or inserting its row must leave the map exactly as it was (no
    // empty record `lookup` could find and `release` could claim, the same rule as a refused Repair above).
    if (target_row == targets_.end() || target_row->second == nullptr) {
        std::shared_ptr<TargetObjects> created = std::make_shared<TargetObjects>();
        if (target_row == targets_.end()) {
            const auto inserted = targets_.try_emplace(&target, std::move(created));
            (void)inserted.second;
            target_row = inserted.first;
        }
        else {
            target_row->second = std::move(created);
        }
    }
    TargetObjects& images = *target_row->second;
    const auto     answer_record = [&lender_out, &lender_record](std::shared_ptr<TargetObjects> built) -> std::shared_ptr<TargetObjects> {
        if (built != nullptr && lender_out != nullptr) {
            *lender_out = lender_record;
        }
        return built;
    };

    switch (answer.action) {
    case TargetAction::None: return answer_record(target_row->second);
    case TargetAction::Repair: return nullptr; // refused above; kept so the enum stays exhaustive
    case TargetAction::ResizeInPlace:
        images.desc = request.wanted;
        if (!resizeTarget(*device_.table, device_.device, *device_.allocator, images, device_.tokens)) {
            const TargetRefusal refusal{ TargetRefusalCause::ResizeFailed, std::nullopt, std::nullopt };
            reportRefusal(episodes_, sink, target, request, *facts_, refusal, pending);
            return nullptr;
        }
        episodes_[TargetRefusalCause::ResizeFailed].rearm();
        return answer_record(target_row->second);
    case TargetAction::Rebuild:
        // The shape changed: the attachments are rebuilt; pipelines are keyed by compatibility, so the ones built for
        // the old shape are simply never asked for again.
        destroyTarget(*device_.table, device_.device, *device_.allocator, images);
        images.desc = request.wanted;
        if (lender_record != nullptr && !request.lender.is_self) {
            images.borrowDepthFrom(lender_record, lender_token);
        }
        if (!buildTarget(*device_.table, device_.device, *device_.allocator, images, device_.tokens)) {
            const TargetRefusal refusal{ TargetRefusalCause::BuildFailed, std::nullopt, std::nullopt };
            reportRefusal(episodes_, sink, target, request, *facts_, refusal, pending);
            return nullptr;
        }
        episodes_[TargetRefusalCause::BuildFailed].rearm();
        return answer_record(target_row->second);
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

bool TargetTable::tryClaim(const Target target, const FrameDriverId driver)
{
    const std::lock_guard<std::mutex> claims_held(claims_mutex_);
    const auto [found, inserted] = holders_.try_emplace(target, driver);
    if (inserted) {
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
