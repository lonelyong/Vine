#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>
#include <optional>
#include <vector>

#include <volk.h>

#include <vine/graphics/FrameReport.hpp>

VN_BACKEND_VK_NS_BEGIN

class DeviceCore;
struct DeviceFacts;
struct FrameHead;

/**
 * @brief One frame driver's GPU timestamp clock: query-pool ownership, sampling cadence, boundary writing and readback.
 *
 * @details
 * - The clock owns the timestamp query pool and grows it between frames; its cadence is fixed here (`kSampleFrames`)
 *   instead of being spread across the driver. The frame driver asks it to open a frame, write pass boundaries and
 *   read the completed frame back; `FrameDriver` only decides where the commands belong in the command buffer.
 * - Readback classifies `VK_ERROR_DEVICE_LOST` through the device's one loss recorder (`DeviceCore::noteDeviceLost`):
 *   a lost device must end the session instead of looking like a frame with no timing.
 */
class VN_BACKEND_VK_API FrameClock final {
  public:
    /// How often the GPU clock is sampled: every Nth frame, starting with the first.
    static constexpr std::uint64_t kSampleFrames = 30U;

    FrameClock() = default;
    ~FrameClock();

    FrameClock(const FrameClock&)            = delete;
    FrameClock& operator=(const FrameClock&) = delete;

  public:
    /** @brief Binds the clock to a device and its immutable timestamp facts; destroys any previous pool. */
    [[nodiscard]] bool create(const VolkDeviceTable& table, VkDevice device, const DeviceFacts& facts) noexcept;

    /** @brief Destroys the query pool (device idle; idempotent). */
    void destroy() noexcept;

    /** @brief Answers whether a pool exists and timestamps are engaged. */
    bool ready() const noexcept;

    /** @brief Pure cadence rule: whether @p frame_number (1-based) is a sampled frame. */
    static constexpr bool samplesOn(const std::uint64_t frame_number) noexcept
    {
        return frame_number != 0U && (frame_number % kSampleFrames) == 1U;
    }

    /**
     * @brief Opens one frame's clock: advances cadence, grows the pool if needed, resets and writes the start stamp.
     *
     * @param commands   The frame's command buffer (outside any rendering instance).
     * @param query_count The frame's query count (2 + pass count).
     * @return true when this frame is sampled and its start stamp was written.
     */
    [[nodiscard]] bool beginFrame(VkCommandBuffer commands, std::uint32_t query_count) noexcept;

    /** @brief Writes the frame-end stamp (query 1) after the present transition. */
    void writeEnd(VkCommandBuffer commands) noexcept;

    /** @brief Writes pass @p pass_index's closing boundary stamp (query 2 + pass_index). */
    void writePassBoundary(VkCommandBuffer commands, std::uint32_t pass_index) noexcept;

    /**
     * @brief Reads the completed frame's timestamps into @p FrameTiming.
     *
     * @param head       The frame's head (pass names for per-pass attribution).
     * @param pass_count The number of passes the frame wrote boundaries for.
     * @param owner      The device; a lost query result is routed to its session-loss recorder.
     * @return The timing, or null when the frame was not sampled or the driver did not answer.
     */
    [[nodiscard]] std::optional<vn::graphics::FrameTiming>
    read(const FrameHead& head, std::uint32_t pass_count, DeviceCore& owner);

    /** @brief Gets how many frames this clock has opened (cadence witness). */
    std::uint64_t openedFrames() const noexcept
    {
        return clock_frames_;
    }

  private:
    [[nodiscard]] bool ensureQueries(std::uint32_t needed) noexcept;

    const VolkDeviceTable* table_{ nullptr };
    VkDevice               device_{ VK_NULL_HANDLE };
    float                  timestamp_period_{ 0.0F };
    VkQueryPool            pool_{ VK_NULL_HANDLE };
    std::uint32_t          query_capacity_{ 0 };
    std::uint32_t          frame_queries_{ 0 };
    bool                   timestamps_{ false };
    bool                   frame_sampled_{ false };
    std::uint64_t          clock_frames_{ 0 };
    /// Reused readback sample buffer (one per query of the sampled frame), keeping capacity across reads.
    std::vector<std::uint64_t> stamps_{};
};

VN_BACKEND_VK_NS_END
