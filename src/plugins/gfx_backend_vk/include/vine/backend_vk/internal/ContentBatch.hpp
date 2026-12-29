#pragma once

#include <vine/backend_vk/backend_vk_global.hpp>

#include <cstdint>

VN_BACKEND_VK_NS_BEGIN

/**
 * @brief The identity of ONE frame driver's upload batch: the book its recorded copies are published or abandoned under.
 *
 * @details
 * - A BATCH IS A FRAME DRIVER (`C2`), not one upload: a frame and its warm-up record into the same command buffer and
 *   wait on the same fence, so "the command buffer that recorded these copies has completed" is a fact about the
 *   DRIVER. `ContentUploadBatches` is the ONE id authority: `ContentCaches::openUploadBatch()` calls its `open()` and
 *   returns the RAII handle when a driver's scratch is created; the handle's destruction closes the batch and drops
 *   its reusable books when the scratch is destroyed; each unit creates its book on the driver's first upload and
 *   keeps it across frames, while `ContentCaches::endFrame` settles the frame's outcome (publishing or abandoning
 *   pending copies) without dropping the book. `ContentCaches::hasPendingUploads` asks whether a copy is in flight.
 * - ONE CONCEPT, TWO TABLES (`G1` / `G6`): the image cache (`ContentImages`) and the stream cache (`StreamCache`)
 *   each keep their own pending entries and staging buffers under this id, and neither includes the other - the id
 *   lives in its own header so both name the same value without one unit depending on the other. Neither unit mints
 *   ids: both receive the coordinator's `ContentBatchId`.
 * - 0 IS "NOBODY": ids start at 1 and are never reused, so a real batch is never 0.
 */
using ContentBatchId = std::uint64_t;

VN_BACKEND_VK_NS_END
