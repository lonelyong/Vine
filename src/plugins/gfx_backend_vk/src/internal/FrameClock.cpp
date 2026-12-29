#include <vine/backend_vk/internal/FrameClock.hpp>

#include <algorithm>
#include <vector>

#include <volk.h>

#include <vine/backend_vk/internal/DeviceCore.hpp>
#include <vine/backend_vk/internal/DeviceFacts.hpp>
#include <vine/backend_vk/internal/FrameDriver.hpp>
#include <vine/backend_vk/internal/FrameHead.hpp>

VN_BACKEND_VK_NS_BEGIN

FrameClock::~FrameClock()
{
    destroy();
}

bool FrameClock::create(const VolkDeviceTable& table, const VkDevice device, const DeviceFacts& facts) noexcept
{
    destroy();
    table_            = &table;
    device_           = device;
    timestamp_period_ = facts.timestamp_period;
    if (device == VK_NULL_HANDLE || !facts.timestamps_supported) {
        return true; // a device without a clock keeps the clock disengaged, not failed
    }
    if (!ensureQueries(2U)) {
        return true;
    }
    timestamps_ = facts.timestamps_supported;
    return true;
}

void FrameClock::destroy() noexcept
{
    if (table_ != nullptr && device_ != VK_NULL_HANDLE && pool_ != VK_NULL_HANDLE) {
        table_->vkDestroyQueryPool(device_, pool_, nullptr);
    }
    pool_           = VK_NULL_HANDLE;
    query_capacity_ = 0U;
    frame_queries_  = 0U;
    timestamps_     = false;
    frame_sampled_  = false;
    clock_frames_   = 0U;
    table_          = nullptr;
    device_         = VK_NULL_HANDLE;
    timestamp_period_ = 0.0F;
}

bool FrameClock::ready() const noexcept
{
    return timestamps_ && pool_ != VK_NULL_HANDLE;
}

bool FrameClock::ensureQueries(const std::uint32_t needed) noexcept
{
    if (table_ == nullptr || device_ == VK_NULL_HANDLE) {
        return false;
    }
    if (pool_ != VK_NULL_HANDLE && query_capacity_ >= needed) {
        return true;
    }
    if (pool_ != VK_NULL_HANDLE) {
        table_->vkDestroyQueryPool(device_, pool_, nullptr);
        pool_           = VK_NULL_HANDLE;
        query_capacity_ = 0U;
    }
    VkQueryPoolCreateInfo info{};
    info.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = needed;
    if (table_->vkCreateQueryPool(device_, &info, nullptr, &pool_) != VK_SUCCESS) {
        pool_ = VK_NULL_HANDLE;
        query_capacity_ = 0U;
        return false;
    }
    query_capacity_ = needed;
    timestamps_     = true;
    return true;
}

bool FrameClock::beginFrame(const VkCommandBuffer commands, const std::uint32_t query_count) noexcept
{
    frame_sampled_ = false;
    frame_queries_ = query_count;
    ++clock_frames_;
    if (!timestamps_ || !samplesOn(clock_frames_) || commands == VK_NULL_HANDLE) {
        return false;
    }
    if (!ensureQueries(query_count)) {
        return false;
    }
    table_->vkCmdResetQueryPool(commands, pool_, 0U, query_count);
    table_->vkCmdWriteTimestamp2(commands, kFrameClockStartStage, pool_, 0U);
    frame_sampled_ = true;
    return true;
}

void FrameClock::writeEnd(const VkCommandBuffer commands) noexcept
{
    if (!frame_sampled_) {
        return;
    }
    table_->vkCmdWriteTimestamp2(commands, kPassClockBoundaryStage, pool_, 1U);
}

void FrameClock::writePassBoundary(const VkCommandBuffer commands, const std::uint32_t pass_index) noexcept
{
    if (!frame_sampled_) {
        return;
    }
    table_->vkCmdWriteTimestamp2(commands, kPassClockBoundaryStage, pool_, 2U + pass_index);
}

std::optional<vn::graphics::FrameTiming> FrameClock::read(const FrameHead& head, const std::uint32_t pass_count, DeviceCore& owner)
{
    if (!frame_sampled_ || table_ == nullptr || device_ == VK_NULL_HANDLE || pool_ == VK_NULL_HANDLE) {
        return std::nullopt;
    }
    std::vector<std::uint64_t> stamps(static_cast<std::size_t>(frame_queries_), 0U);
    const VkResult result = table_->vkGetQueryPoolResults(device_,
                                                          pool_,
                                                          0U,
                                                          frame_queries_,
                                                          stamps.size() * sizeof(std::uint64_t),
                                                          stamps.data(),
                                                          sizeof(std::uint64_t),
                                                          VK_QUERY_RESULT_64_BIT);
    if (result == VK_ERROR_DEVICE_LOST) {
        (void)owner.noteDeviceLost(result, "vkGetQueryPoolResults");
        return std::nullopt;
    }
    if (result != VK_SUCCESS || frame_queries_ < 2U || stamps[1] <= stamps[0]) {
        return std::nullopt;
    }
    const double                   to_micros = static_cast<double>(timestamp_period_) / 1000.0;
    vn::graphics::FrameTiming      timing;
    timing.gpu_micros = static_cast<std::uint64_t>(static_cast<double>(stamps[1] - stamps[0]) * to_micros);
    const std::span<const FrameHead::Pass> passes = head.passes();
    timing.passes.reserve(pass_count);
    for (std::uint32_t index = 0U; index < pass_count; ++index) {
        const std::size_t from_index = index == 0U ? 0U : 1U + index;
        const std::size_t to_index   = 2U + index;
        if (to_index >= stamps.size()) {
            break;
        }
        const std::uint64_t from = stamps[from_index];
        const std::uint64_t to   = stamps[to_index];
        vn::graphics::PassTiming entry;
        if (index < passes.size() && passes[index].entry != nullptr && passes[index].entry->pass != nullptr) {
            entry.pass = passes[index].entry->pass->name();
        }
        entry.gpu_micros = to > from ? static_cast<std::uint64_t>(static_cast<double>(to - from) * to_micros) : 0U;
        timing.passes.push_back(std::move(entry));
    }
    return timing;
}

VN_BACKEND_VK_NS_END
