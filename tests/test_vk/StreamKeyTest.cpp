/**
 * @brief T74's identity rule, testable with no device: a `StreamKey` names the BYTES, so it is `(source, revision)`.
 *
 * What this pins (`.ai/design/vk-backend.md` F9, `graphics-content-lifecycle.md` 2.5, and the plan
 * `.ai/research/graphics-2026-12-03-t74-uploaded-bytes-are-shared.md`):
 *   - ONE KEY PER BUFFER, NOT PER SLICE: two segments of one buffer are two READERS of one upload, so the slice is not
 *     part of the identity - a key that carried it would upload the same bytes once per segment;
 *   - A NEW REVISION IS A NEW KEY: `Buffer::setRevision` (the `Edit` scope's announcement) is what makes the device
 *     copy the bytes again, and it must be impossible for a key to answer for bytes it never held;
 *   - A NULL BUFFER NAMES NOTHING: an empty channel is a hole, not an upload of zero bytes.
 *
 * No device is created: `StreamKey` is a value, and these are the properties the table's correctness rests on.
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/backend_vk/internal/StreamKey.hpp>

using vn::intrusive_ptr;
using vn::backend_vk::streamKeyOf;
using vn::backend_vk::StreamKey;
using vn::backend_vk::StreamKeyHash;

namespace
{

/// @brief A buffer of @p count floats (an upload candidate).
[[nodiscard]] intrusive_ptr<const vn::Buffer<float>> floatBuffer(const std::size_t count)
{
    return intrusive_ptr<const vn::Buffer<float>>(new vn::Buffer<float>(std::vector<float>(count, 0.0F)));
}

} // namespace

TEST(StreamKeyTest, OneBufferIsOneKeyHoweverItIsSliced)
{
    // A SLICE IS A READER'S VIEW (see `BufferSlice`): the bytes are the buffer's, so two segments of it name ONE upload.
    // The key has no field a reader could disagree about - that is the property, not an omission.
    const intrusive_ptr<const vn::Buffer<float>> arena = floatBuffer(18U);
    const StreamKey shared = streamKeyOf(arena.get());

    EXPECT_EQ(shared, (StreamKey{ arena.get(), arena->revision() })) << "the key is not (address, revision)";
    EXPECT_EQ(StreamKeyHash{}(shared), StreamKeyHash{}(streamKeyOf(arena.get()))) << "the same bytes hashed two ways";
}

TEST(StreamKeyTest, AByteEditIsANewKey)
{
    // THE ANNOUNCEMENT THAT DECIDES A RE-UPLOAD IS THE BUFFER'S (`Buffer::setRevision`, or the `Edit` scope's end): the
    // address stays and the revision moves, so the key moves and the device copies the new bytes.
    const intrusive_ptr<vn::Buffer<float>> buffer = intrusive_ptr<vn::Buffer<float>>(new vn::Buffer<float>(std::vector<float>(3U, 0.0F)));
    const StreamKey before = streamKeyOf(buffer.get());

    {
        // An `Edit` scope is the ordinary writer: it announces once when it ends.
        auto edit = buffer->edit();
        edit.data()[0] = 1.0F;
    }

    const StreamKey after = streamKeyOf(buffer.get());
    EXPECT_NE(before, after) << "a byte edit kept the key, so the device would keep serving the old bytes";
    EXPECT_EQ(before.source, after.source) << "an edit is the same object";
    EXPECT_EQ(after.revision, before.revision + 1U) << "the edit announced something other than one revision";
    EXPECT_NE(StreamKeyHash{}(before), StreamKeyHash{}(after)) << "a new revision must not collide with the old one";
}

TEST(StreamKeyTest, ADifferentBufferIsAnotherKeyEvenAtTheSameRevision)
{
    // TWO FRESH BUFFERS BOTH START AT REVISION 0, so the revision alone is not an identity. The address completes it -
    // and it is sound because the entry that holds a key also HOLDS the buffer (ADR-2026-11-09), so an address cannot be
    // recycled while its key exists.
    const intrusive_ptr<const vn::Buffer<float>> first  = floatBuffer(3U);
    const intrusive_ptr<const vn::Buffer<float>> second = floatBuffer(3U);

    ASSERT_NE(first.get(), second.get());
    EXPECT_EQ(first->revision(), second->revision());
    EXPECT_NE(streamKeyOf(first.get()), streamKeyOf(second.get())) << "two objects at revision 0 read as one upload";
}

TEST(StreamKeyTest, ANullBufferNamesNothing)
{
    // AN EMPTY CHANNEL IS A HOLE, not an upload of zero bytes: the cache only builds a stream from bytes that exist, so
    // a null buffer has to answer a key no entry can be filed under (see `ContentCaches::ensureStream`).
    const intrusive_ptr<const vn::Buffer<float>> none;
    EXPECT_EQ(streamKeyOf(none.get()), StreamKey{}) << "a null buffer produced a key an entry could be filed under";
}

TEST(StreamKeyTest, TheRevisionOfOneKindDoesNotShareAKeyWithTheOther)
{
    // THE ELEMENT TYPE IS PART OF THE IDENTITY THROUGH THE ADDRESS, not through a field: a `Buffer<float>` and a
    // `Buffer<std::uint32_t>` are different objects, so their keys differ however their revisions read.
    const intrusive_ptr<const vn::Buffer<float>>        scalars = floatBuffer(3U);
    const intrusive_ptr<const vn::Buffer<std::uint32_t>> indices =
        intrusive_ptr<const vn::Buffer<std::uint32_t>>(new vn::Buffer<std::uint32_t>(std::vector<std::uint32_t>{ 0U, 1U, 2U }));

    ASSERT_EQ(scalars->revision(), indices->revision());
    EXPECT_NE(streamKeyOf(scalars.get()), streamKeyOf(indices.get())) << "a vertex buffer and an index buffer shared one key";
}
