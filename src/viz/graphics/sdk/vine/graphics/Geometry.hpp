#pragma once
#include "graphics_global.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/geom/spatial/Bvh.hpp>
#include <vine/geom/spatial/BvhBuilder.hpp>
#include <vine/models/Array.hpp>
#include <vine/models/Shape.hpp>
#include <vine/Ptr.hpp>

#include "ContentId.hpp"
#include "DescriptionCache.hpp"
#include "MaterialBinding.hpp"
#include "Node.hpp"
#include "Primitive.hpp"
#include "ShaderAbi.hpp"

VN_GRAPHICS_NS_BEGIN

class ShaderProgram;

/**
 * @brief Primitives per leaf the engine builds its own pick trees with.
 *
 * @details
 * - A tree stores a box per NODE, not per primitive, so the leaf size is what decides which of the two dominates: a
 *   leaf of four pays roughly half a node per triangle, a leaf of sixty-four pays about a thirty-second. What the
 *   coarse leaf costs is exact triangle tests on a pick - a ray crosses a handful of leaves, and one test is tens of
 *   nanoseconds - which is why 64 is the engine's choice rather than the geometry library's own default.
 * - It is a POLICY of this layer, not of `vn::geom::spatial`: a small mesh wants the library's fine default, and a
 *   caller that wants another shape passes its own `BvhBuilder` to `Geometry::prepareBvh()`.
 */
inline constexpr unsigned kPickTreeLeafSize = 64u;

/**
 * @brief The builder `Geometry::prepareBvh()` uses when the caller names none.
 *
 * @details
 * - One spelling of "the tree this engine builds for picking", so the leaf size above is stated once and a test can
 *   ask for the same shape without repeating the number.
 *
 * @return A builder configured with @ref kPickTreeLeafSize.
 */
inline vn::geom::spatial::BvhBuilder pickTreeBuilder()
{
    vn::geom::spatial::BvhBuilder builder;
    builder.leafSize(kPickTreeLeafSize);
    return builder;
}

/**
 * @brief A per-vertex channel bound to a shader attribute location.
 *
 * @details
 * - A read-only VIEW of per-vertex scalars (`components` of them per vertex) plus the buffer holding them.
 *   Generic and backend-agnostic: a canonical channel sits where the shader ABI says (attributeLocation(),
 *   see ShaderAbi.hpp - positions, normals, colour, the reserved texcoord slot); any other location carries
 *   a custom channel. Attach channels via Geometry::addBuffer().
 * - It holds the BUFFER, not an owned array: the scalars it reads ARE the vertex data, so a mesh and a
 *   geometry read ONE allocation instead of repacking.
 * - A channel is a SEGMENT PLUS A STRIDE. "Which buffer, where the segment starts, how much it covers" is
 *   BufferSlice (see Buffer.hpp), the same value the index stream and future streams are described by, and
 *   scalarSlice() hands the segment out as one - so the slicing rules (an offset past the end clamps, a
 *   count of 0 is "the rest of the buffer", the length follows the buffer as it grows) live in ONE place.
 * - It is COMPOSITION, not inheritance, deliberately: a channel is not a segment - it is a segment
 *   INTERPRETED with a vertex stride - and a channel passed where a segment is expected would silently
 *   lose that stride. A segment is what a channel HAS and can hand over (scalarSlice(), fromSlice()).
 * - The buffer is re-read on every access rather than snapshotted: growing it cannot leave the channel
 *   pointing at freed memory, and the scalar count simply follows.
 * - `offset` (in SCALARS, not vertices) plus `scalarCount` (0 = the rest of the buffer) make a channel a
 *   SLICE: one arena buffer can hold every geometry's vertices - "one big buffer, one segment per
 *   geometry" - without a repack. The channel's own scalars are scalars(), its own length floatCount();
 *   the buffer may be larger than either.
 * - The component count IS the stride of the scalars: every consumer steps by it (vertexCount() / xyz() /
 *   stride(), never "three floats per vertex"), so a vec4 position channel keeps its xyz and skips the
 *   trailing w.
 */
struct VN_GRAPHICS_API AttributeChannel {
    /// Largest component count a vertex attribute can state (a float vec4 is four scalars).
    static constexpr std::uint32_t kMaxComponents = 4u;

    /// The scalars, or null when the channel holds nothing. Not snapshotted: every accessor reads through it.
    sptr<const vn::Buffer<float>> values;
    /// Scalar components per vertex (1..4).
    std::uint32_t components{ 0 };
    /// First scalar of this channel inside @ref values (0 = the buffer's start).
    std::size_t offset{ 0 };
    /// Scalars this channel reads, or 0 for "the rest of @ref values from @ref offset" (the growing case).
    std::size_t scalarCount{ 0 };

    /**
     * @brief Builds a channel that OWNS @p values as its scalars.
     *
     * @details
     * - For a caller that has the scalars in hand - a channel authored by hand, or one repacked because
     *   its layout did not match a shared buffer's. The values are moved in, so nothing is copied.
     *
     * @param values Packed per-vertex scalars.
     * @param components Scalar components per vertex (1..kMaxComponents; 0 makes the channel empty).
     * @return The channel, owning that storage.
     */
    static AttributeChannel packed(std::vector<float> values, std::uint32_t components)
    {
        AttributeChannel out;
        out.values     = vn::make_shared<vn::Buffer<float>>(std::move(values));
        out.components = components;
        return out;
    }

    /**
     * @brief Builds a channel that reads @p values, which the caller (or another holder) keeps owning.
     *
     * @details
     * - The counterpart of packed() for a source that already owns packed scalars - a models::Mesh
     *   hands its attribute buffer straight over, so no second allocation exists and nothing is converted.
     *
     * @param values       Buffer to read, or null for an empty channel.
     * @param components   Scalar components per vertex (1..kMaxComponents; 0 makes the channel empty).
     * @param offset       First scalar to read (0 = the buffer's start). Use slice() to state this in
     *                     VERTICES instead, which is what an arena's segment usually is.
     * @param scalar_count Scalars to read, or 0 for the rest of @p values from @p offset.
     * @return The channel, reading that buffer's scalars.
     */
    static AttributeChannel
    shared(sptr<const vn::Buffer<float>> values, std::uint32_t components, std::size_t offset = 0u, std::size_t scalar_count = 0u)
    {
        AttributeChannel out;
        out.values      = std::move(values);
        out.components  = components;
        out.offset      = offset;
        out.scalarCount = scalar_count;
        return out;
    }

    /**
     * @brief Builds a channel reading @p vertex_count vertices of @p values from vertex @p first_vertex on.
     *
     * @details
     * - The entry point for an ARENA: one buffer holds several geometries' vertices, and each geometry
     *   states the segment it reads in the unit it authors vertices in; the conversion to the scalar offset
     *   the channel stores happens here, so a caller cannot get the stride wrong.
     * - It is ALSO the only way a CANONICAL channel states a segment: the convenience setters
     *   (setPositions / setNormals / setTexcoords2 / setTexcoords3) state a whole buffer, and a slice is
     *   attached through the general door - geometry->addBuffer(location, AttributeChannel::slice(...)).
     *
     * @param values       Buffer to read (the arena), or null for an empty channel.
     * @param components   Scalar components per vertex (1..kMaxComponents; 0 makes the channel empty).
     * @param first_vertex First vertex of this channel's segment.
     * @param vertex_count Vertices in the segment (0 for the rest of the buffer from @p first_vertex).
     * @return The channel, reading that segment.
     */
    static AttributeChannel
    slice(sptr<const vn::Buffer<float>> values, std::uint32_t components, std::size_t first_vertex, std::size_t vertex_count)
    {
        return shared(std::move(values), components, first_vertex * components, vertex_count == 0u ? 0u : vertex_count * components);
    }

    /**
     * @brief Builds a channel reading @p slice with @p components scalars per vertex.
     *
     * @details
     * - The counterpart of scalarSlice(): for a caller that holds the segment (a device upload plan, a
     *   stream table, another channel's scalars) and the stride separately. The slice's own rules apply
     *   unchanged - a null buffer is an empty channel, a count of 0 is "the rest of it".
     *
     * @param slice      Segment of a float buffer this channel reads.
     * @param components Scalar components per vertex (1..4); 0 makes the channel empty.
     * @return The channel.
     */
    static AttributeChannel fromSlice(BufferSlice<float> slice, std::uint32_t components)
    {
        AttributeChannel out;
        out.values      = std::move(slice.values);
        out.components  = components;
        out.offset      = slice.first;
        out.scalarCount = slice.count;
        return out;
    }

    /**
     * @brief Returns whether this channel carries no usable layout or scalars.
     *
     * @details
     * - True for a null buffer, zero components (no stride) or an empty slice; such a channel is absent wherever it
     *   is attached.
     */
    bool empty() const
    {
        return components == 0u || floatCount() == 0u;
    }

    /** @brief Returns the packed scalars as a view.
     *
     * @return This CHANNEL's scalars (from @ref offset onwards), empty when it holds none. It is a view over
     *         the buffer, so it must not outlive it.
     */
    std::span<const float> scalars() const
    {
        if (values == nullptr) {
            return {};
        }
        return values->view().subspan(std::min(offset, values->size()), floatCount());
    }

    /** @brief Returns the number of packed scalars this CHANNEL reads.
     *
     * @details
     * - Not the buffer's size: a slice reads its own range (see @ref offset / @ref scalarCount), and a
     *   channel with no fixed count follows the buffer as it grows.
     *
     * @return Scalar count (`vertexCount() * stride()` when the length divides evenly).
     */
    std::size_t floatCount() const
    {
        // The slicing rule itself lives in ONE place (BufferSlice): an offset past the end clamps
        // and a count of 0 means "the rest of the buffer". A channel is the same shape as the
        // index stream and as any stream added later — see scalarSlice().
        return BufferSlice<float>::resolvedLength(values != nullptr ? values->size() : 0u, offset, scalarCount);
    }

    /**
     * @brief Returns this channel as a plain segment of its buffer, in SCALARS.
     *
     * @details
     * - The bridge that makes a channel and every other stream one kind of thing: a consumer that only
     *   needs "which buffer, from where, how much" (a device upload, a copy, an aliasing check) reads this
     *   instead of the vertex-level view, and the slicing rules it gets are the same ones the index stream
     *   and a future custom stream follow (see BufferSlice).
     * - The vertex layout (components) is NOT part of it: a segment counts scalars, and how they group into
     *   vertices is the channel's business.
     *
     * @return The channel's scalars as a segment.
     */
    BufferSlice<float> scalarSlice() const
    {
        return BufferSlice<float>::slice(values, offset, scalarCount);
    }

    /** @brief Returns the stride (scalar floats per vertex).
     *
     * Zero means the buffer carries no usable layout, which every accessor
     * treats as empty.
     *
     * @return Components per vertex as declared by the buffer.
     */
    std::uint32_t stride() const
    {
        return components;
    }

    /** @brief Returns the number of complete vertices in this channel's scalars.
     *
     * The vertex count is `floatCount() / components`; a trailing partial
     * vertex is not counted. A zero stride yields 0.
     *
     * @return Number of vertices that can be read with a full stride.
     */
    std::size_t vertexCount() const
    {
        if (components == 0u) {
            return 0u;
        }
        return floatCount() / components;
    }

    /** @brief Reads the xyz of a vertex of this channel, skipping any trailing component.
     *
     * @details
     * - Requires a 3- or 4-component channel and @p vertex < vertexCount(); both are the caller's contract,
     *   matching the backend's attribute handling. The index is relative to the CHANNEL, so vertex 0 of a
     *   slice is the segment's first vertex, not the buffer's.
     *
     * @param vertex Vertex index in [0, vertexCount()).
     * @return The vertex's x, y and z scalars.
     */
    std::array<float, 3> xyz(std::size_t vertex) const
    {
        const std::span<const float> data = scalars();
        const std::size_t            base = vertex * components;
        return { data[base], data[base + 1u], data[base + 2u] };
    }

    /** @brief Views a three-scalar channel as Vec3 elements.
     *
     * @details
     * - The scalars of an xyz channel ARE Vec3 elements (Vector3 unions `{T x, y, z}` and `T data[3]`),
     *   the same reinterpretation models::Mesh makes for its own storage - a consumer reads an xyz
     *   channel without copying it.
     * - Any other stride yields an empty span, so a caller need not check before calling. The view starts
     *   at this channel's first scalar (see @ref offset), so a slice's vertex 0 is its own first vertex.
     *
     * @return The channel as Vec3 elements, empty unless the stride is exactly three scalars.
     */
    std::span<const vn::math::Vec3f> vec3View() const
    {
        constexpr std::uint32_t kVec3Scalars = 3u;
        if (components != kVec3Scalars) {
            return {};
        }
        const std::span<const float> data = scalars();
        return { reinterpret_cast<const vn::math::Vec3f*>(data.data()), data.size() / kVec3Scalars };
    }

    /**
     * @brief Compares every channel field (buffer handle, components, offset, scalar count).
     *
     * @details
     * - Value equality, not byte equality: two channels naming the same buffer and slice are equal even if the
     *   buffer's bytes were edited in place. The buffer's revision carries bytes. Defaulted so a new field cannot
     *   be left out of the comparison.
     *
     * @param other Channel to compare against.
     * @return true when all fields agree.
     */
    bool operator==(const AttributeChannel& other) const noexcept = default;
};

/**
 * @brief One of a geometry's channels, with the shader attribute location it binds to.
 *
 * @details
 * - `AttributeChannel` describes the segment and its stride; the location is what makes it a DECLARATION rather than
 *   data (see ShaderAbi for the canonical ones). Kept apart so one description can carry the pairs in binding order.
 */
struct VN_GRAPHICS_API GeometryChannel {
    /// Shader attribute location this channel feeds.
    std::uint32_t location{ 0 };
    /// The segment (buffer, offset, count) and its components per vertex.
    AttributeChannel channel{};

    /** @brief Compares the location and the channel by value (defaulted over both fields). */
    bool operator==(const GeometryChannel& other) const noexcept = default;
};

namespace detail
{

/**
 * @brief Exact identity of one attribute-channel stream: the buffer, its revision, the raw slice and the stride.
 *
 * @details
 * - This is the shared key of the per-object local-bounds cache and the scene-owned `DerivedStreamCache`: both must
 *   miss on exactly the same change (a different buffer, an announced byte edit, a different slice or stride) and
 *   hit on the same immutable stream across placements. It carries no ownership: a cache that must prove liveness
 *   holds its own weak lease beside the key.
 */
struct VN_GRAPHICS_API ChannelStreamIdentity {
    /// Source buffer address, or null when there is no stream.
    const void* buffer{ nullptr };
    /// The buffer revision the bytes were read at.
    std::uint64_t revision{ 0 };
    /// First scalar of the channel's segment.
    std::size_t offset{ 0 };
    /// Scalars the channel states (0 = the rest of the buffer from @ref offset).
    std::size_t scalar_count{ 0 };
    /// Scalars per vertex (the stride; 1..4).
    std::uint32_t components{ 0 };

    constexpr bool operator==(const ChannelStreamIdentity&) const noexcept = default;
};

/**
 * @brief Exact identity of one index stream: the buffer, its revision and the raw slice.
 *
 * @details
 * - Null `buffer` is the canonical non-indexed stream (the other fields are zero).
 */
struct VN_GRAPHICS_API IndexStreamIdentity {
    /// Index buffer address, or null for a non-indexed draw.
    const void* buffer{ nullptr };
    /// The buffer revision the indices were read at.
    std::uint64_t revision{ 0 };
    /// First index of the draw's segment.
    std::size_t first{ 0 };
    /// Indices the draw states (0 = the rest of the buffer from @ref first).
    std::size_t count{ 0 };

    constexpr bool operator==(const IndexStreamIdentity&) const noexcept = default;
};

/**
 * @brief Exact identity of one draw's triangle/segment stream: positions + indices + topology.
 */
struct VN_GRAPHICS_API DrawStreamIdentity {
    /// Vertex-position channel identity.
    ChannelStreamIdentity positions{};
    /// Index stream identity (null buffer when non-indexed).
    IndexStreamIdentity indices{};
    /// How the corners assemble.
    Topology topology{ Topology::Triangles };

    constexpr bool operator==(const DrawStreamIdentity&) const noexcept = default;
};

/**
 * @brief Reads the exact identity of a position channel, or nullopt when it cannot carry a usable draw stream.
 *
 * @details
 * - Usable means: the channel exists, holds a buffer, has at least three components (xyz) and covers at least one
 *   scalar. Both the per-object and scene caches use this one rule so they cannot disagree about what a stream is.
 *
 * @param positions Position channel to read, or null.
 * @return The identity, or nullopt for an absent/empty/unusable positions channel.
 */
[[nodiscard]] inline std::optional<ChannelStreamIdentity> positionStreamIdentity(const AttributeChannel* positions) noexcept
{
    if (positions == nullptr || positions->values == nullptr || positions->components < 3u || positions->empty()) {
        return std::nullopt;
    }
    return ChannelStreamIdentity{ positions->values.get(), positions->values->revision(), positions->offset, positions->scalarCount,
                                  positions->components };
}

/**
 * @brief Reads the exact identity of @p primitive's index stream (absent indices yield a default null identity).
 *
 * @param primitive Draw whose index span is read.
 * @return The index stream identity.
 */
[[nodiscard]] inline IndexStreamIdentity indexStreamIdentity(const Primitive& primitive) noexcept
{
    if (primitive.indices.values == nullptr) {
        return {};
    }
    return IndexStreamIdentity{ primitive.indices.values.get(), primitive.indices.values->revision(), primitive.indices.first,
                                primitive.indices.count };
}

/**
 * @brief Composes a draw's exact stream identity from its position identity and @p primitive.
 *
 * @param positions Position channel identity (see positionStreamIdentity()).
 * @param primitive Draw whose index span and topology complete the stream.
 * @return The draw's exact stream identity.
 */
[[nodiscard]] inline DrawStreamIdentity drawStreamIdentity(const ChannelStreamIdentity& positions, const Primitive& primitive) noexcept
{
    return DrawStreamIdentity{ positions, indexStreamIdentity(primitive), primitive.topology };
}

} // namespace detail

/**
 * @brief ONE geometry's shape as an immutable VALUE: the channels it feeds, the draws it makes, and the revision.
 *
 * @details
 * - WHY IT EXISTS. The backend's fact tables are built from a geometry's SHAPE, and reading that shape off the live
 *   object ties the reader to the content's thread (see `.ai/design/graphics-threading.md`). This is what crosses
 *   instead: a snapshot shared by every draw and every pass of it, immutable once built, so a side that owns no
 *   geometry can describe its streams without touching content.
 * - WHAT IT IS NOT. Not the bytes. A channel holds its buffer HANDLE and its slice, so a byte write is announced on
 *   the buffer's own revision and needs no new description - the same division `Geometry::revision()` states.
 * - ONE PER REVISION. `Geometry::description()` returns the cached instance for the geometry's current revision, so
 *   frames with no shape edit share one object and the backend's rows stay put; a new revision is a new value.
 * - IT CARRIES ITS OWN IDENTITY (`G1` / `G4`). @ref ref is `(the geometry's NodeId, the revision this shape was read
 *   at)`, taken when the value was built: a backend table keys a row by it, so "which value is this" travels with the
 *   value and never has to be read off the live geometry on the thread that records (`ContentId.hpp`).
 * - IT NAMES ITS OWN END. A cache that keys a row by this value's IDENTITY (@ref ref) holds a `wptr` of
 *   it, never a share: a weak handle keeps nothing alive, so a cache can learn that the value ended, while the key
 *   itself never changes meaning - a later value the allocator places at the same address is a different key rather
 *   than a row that has to be re-validated.
 * - THREAD [ANY-THREAD VALUE]: every field is set by the constructor and read-only afterwards, so concurrent
 *   readers need no lock; the type has no mutator.
 */
class VN_GRAPHICS_API GeometryDescription final {
  public:
    /**
     * @brief Constructs a description.
     *
     * @param ref        The geometry's identity and the revision the shape was read at (see `contentRefOf`).
     * @param channels   The channels, in the order they were read (the fact builder orders them for binding).
     * @param primitives The draws, in the geometry's own order.
     */
    GeometryDescription(ContentRef ref, std::vector<GeometryChannel> channels, std::vector<Primitive> primitives);

    /** @brief Destroys the description; the weak monitor block outlives it until the last weak handle drops. */
    ~GeometryDescription();

    /**
     * @brief Gets the geometry revision this shape was read at.
     *
     * @return The geometry revision this shape was read at.
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets this value's identity: the geometry's id and the revision the shape was read at.
     *
     * @details
     * - THE KEY A RESIDENCY TABLE USES, and the reason its key is never an address: a generation-checked id does not
     *   resolve to a later occupant of its slot, so two values that lived at one address are two different keys.
     *
     * @return The ref the value was built for.
     */
    ContentRef ref() const noexcept;

    /**
     * @brief Gets the channels, one per declared attribute location.
     *
     * @return The channels, one per declared attribute location.
     */
    std::span<const GeometryChannel> channels() const noexcept;

    /**
     * @brief Gets the draws, in the geometry's own order.
     *
     * @return The draws, in the geometry's own order.
     */
    std::span<const Primitive> primitives() const noexcept;

  private:
    ContentRef                   ref_;
    std::vector<GeometryChannel> channels_;
    std::vector<Primitive>       primitives_;
};

/**
 * @brief Leaf scene-graph node holding vertex data to render.
 *
 * @details
 * - An OPEN list of attribute buffers (location 0 = positions) plus a list of PRIMITIVES: each is one
 *   draw of that data (topology + index span + the material / program it is shaded with, see Primitive).
 *   The vertex channels are what the primitives share, which is exactly why they live here and the
 *   per-draw facts do not.
 * - It has NO children and NO transform of its own: attach it under a Group / StateNode and place it with
 *   an enclosing transform node (MatrixTransform, PositionAttitudeTransform or AutoTransform), whose chain
 *   (Node::worldMatrix()) positions the data in world space; its world box is the bound of the location-0
 *   positions through that chain.
 * - Visibility / opacity are Node's (the fold rules are the base class's).
 * - THREAD [CONTENT THREAD] (default): shape edits and live shape reads (channels, primitives, bounds) belong to
 *   the content thread that owns the scene. The cross-thread read faces are `description()` and
 *   `cachedDescription()`, both `THREAD [ANY-THREAD LOCKED]` through the description cache (C22); shape edits
 *   remain content-thread acts.
 */
class VN_GRAPHICS_API Geometry : public Node {
    VN_OBJECT_META_DECL;

  public:
    /// The tree a draw's cache holds: the SAME `Bvh<double>` a mesh caches (see Mesh::Bvh), so a mesh-source
    /// geometry can hold the mesh's tree instead of building a second one over the same triangles.
    using Bvh = vn::geom::spatial::Bvh<double>;

    /** @brief Constructs a geometry with no channels and no primitives (it draws nothing until data arrives).
     *
     * @details
     * - The first POSITION channel installs the default draw (triangles, non-indexed): a geometry with data
     *   and no primitive would say every vertex stream and never say how to assemble them. A caller that
     *   wants several parts appends more (addPrimitive); one that wants none at all clears them
     *   (clearPrimitives).
     */
    Geometry();
    ~Geometry();

  public:
    /** @brief Adds or replaces the per-vertex attribute buffer at @p location.
     *
     * @details
     * - The list is OPEN and keyed by shader location: any number of custom channels can be added (only the
     *   backend's max-attribute limit applies). Convention: location 0 holds positions (three components per
     *   vertex) and drives vertex counts and the bounding box; location 1 may hold normals.
     * - An EMPTY channel means absent: a null buffer, a zero-length coverage or a zero component count removes the
     *   location (the same as removeBuffer()). A non-empty channel changes the shape and announces itself: the call
     *   bumps revision() and announces the geometry's content change, so a collected-command memo cannot answer
     *   from the old data and a backend re-describes it. Re-stating the channel already at @p location is a no-op;
     *   the exception is a POSITION channel on a geometry with no primitives, which also installs the default draw
     *   (see the constructor).
     * - The host boundary validates the stride: a component count above AttributeChannel::kMaxComponents (4) has no
     *   vertex format and throws here instead of reaching a backend as an undefined format.
     *
     * @param location Shader attribute location (0 = positions).
     * @param buffer   Packed per-vertex data; an empty channel clears the location.
     * @throws std::invalid_argument when @p buffer.components exceeds AttributeChannel::kMaxComponents.
     */
    void addBuffer(std::uint32_t location, const AttributeChannel& buffer);

    /** @brief Removes the attribute buffer at @p location (if present).
     *
     * @details
     * - A removal that finds a channel changes the shape and bumps revision() itself (see revision()); removing a
     *   location that holds no channel is a no-op.
     *
     * @param location Shader attribute location to clear.
     */
    void removeBuffer(std::uint32_t location);

    /** @brief Returns whether a usable attribute buffer is present at @p location.
     *
     * @param location Shader attribute location to query.
     * @return true when a non-empty channel is attached there.
     */
    bool hasBuffer(std::uint32_t location) const;

    /** @brief Gets the attribute buffer at @p location.
     *
     * @param location Shader attribute location to query.
     * @return The channel, or null when unset.
     */
    rptr<const AttributeChannel> buffer(std::uint32_t location) const;

    /** @brief Gets the number of distinct attribute buffers present.
     *
     * @return The buffer count.
     */
    std::size_t bufferCount() const;

    /** @brief Gets the locations of every attribute buffer (ascending).
     *
     * @return The locations, ascending.
     */
    std::vector<std::uint32_t> bufferLocations() const;

    /** @brief Sets the positions (location 0) by SHARING a vertex buffer, optionally a segment of one.
     *
     * @details
     * - The buffer IS the vertex data (a Vec3f is three floats), so nothing is converted or repacked: a
     *   mesh hands its own storage over and both sides read ONE allocation. The geometry keeps the buffer
     *   alive, and because the channel re-reads it on every access, growing the buffer is followed, not
     *   dangled. A caller holding typed vertices packs them first with packAttribute().
     * - The defaults are the WHOLE buffer (offset 0, no fixed count): the one-buffer-per-geometry case,
     *   following the buffer as it grows. Stating @p first_vertex / @p vertex_count is the ARENA case -
     *   several geometries reading one buffer, each with its own segment, with no copy anywhere.
     * - The units of a segment are VERTICES, not scalars: the stride is the role's, and a caller should not
     *   have to know it. A @p vertex_count of 0 means "the rest of @p positions from @p first_vertex", NOT
     *   an empty channel - to clear the channel, pass a null buffer.
     * - DATA IMPLIES A DRAW: the FIRST positions installed on a primitive-less geometry also state the
     *   default draw (triangles over the vertex streams, non-indexed - see addBuffer). A caller that states
     *   its own draw then REPLACES index 0 (setPrimitive(0, …)) or clears the list first; calling
     *   addPrimitive() after this line APPENDS a second draw, and the default one is a triangle list the
     *   caller never asked for.
     *
     * @param positions    Vertex scalars to read (three floats per vertex), or null for an empty channel.
     * @param first_vertex First vertex of this geometry's segment.
     * @param vertex_count Vertices in the segment, or 0 for the rest of @p positions from @p first_vertex.
     */
    void setPositions(sptr<const vn::Buffer<float>> positions, std::size_t first_vertex = 0u, std::size_t vertex_count = 0u);

    /** @brief Returns whether positions (location 0) are present.
     *
     * @return true when the positions channel holds data.
     */
    bool hasPositions() const;

    /** @brief Gets the number of positions (location 0).
     *
     * @return The vertex count of the positions channel (0 when none).
     */
    std::size_t positionCount() const;

    /** @brief Sets the normals (location 1) by SHARING a vertex buffer, optionally a segment of one.
     *
     * @details
     * - Optional, and NOBODY DERIVES IT: the built-in SMOOTH programs read location 1, so a geometry that authors no
     *   normals leaves their normal undefined (no stage computes one from the positions). The built-in FLAT program
     *   (`BuiltinShaders::flatForwardProgram()`) shades from the face normal it derives in the fragment stage and
     *   needs no channel; content whose smooth shading matters must author normals.
     * - The defaults state the WHOLE buffer; stating a vertex range states an arena's segment (the units
     *   are vertices and a count of 0 means "the rest", exactly as setPositions says).
     *
     * @param normals      Normal scalars to read (three floats per vertex), or null for an empty channel.
     * @param first_vertex First vertex of this geometry's segment.
     * @param vertex_count Vertices in the segment, or 0 for the rest of @p normals from @p first_vertex.
     */
    void setNormals(sptr<const vn::Buffer<float>> normals, std::size_t first_vertex = 0u, std::size_t vertex_count = 0u);

    /** @brief Returns whether normals (location 1) are present.
     *
     * @return true when the normals channel holds data.
     */
    bool hasNormals() const;

    /** @brief Gets the number of normals (location 1).
     *
     * @return The vertex count of the normals channel (0 when none).
     */
    std::size_t normalCount() const;

    /** @brief Sets the texture coordinates (location kTexCoordLocation) made of TWO scalars per vertex.
     *
     * @details
     * - A coordinate channel is a WIDTH and nothing else: what the numbers mean is the sampler's business,
     *   never this class's. Two scalars are the UV pair a 2-D map is sampled with; three (setTexcoords3())
     *   are the vec3 a cube map is sampled by direction with. The engine's own shading preset is the only
     *   layer that interprets them; a program of your own may read the same width as anything.
     * - Optional: a geometry without coordinates still renders, but a material carrying a texture has
     *   nothing to sample it with.
     * - The defaults state the WHOLE buffer; stating a vertex range states an arena's segment (see
     *   setPositions for the units).
     *
     * @param texcoords    Coordinate scalars to read (two floats per vertex), or null for an empty channel.
     * @param first_vertex First vertex of this geometry's segment.
     * @param vertex_count Vertices in the segment, or 0 for the rest of @p texcoords from @p first_vertex.
     */
    void setTexcoords2(sptr<const vn::Buffer<float>> texcoords, std::size_t first_vertex = 0u, std::size_t vertex_count = 0u);

    /** @brief Sets the texture coordinates (location kTexCoordLocation) made of THREE scalars per vertex.
     *
     * @details
     * - The same slot as setTexcoords2() with the other width. This is the vec3 a cube map is sampled by
     *   direction with: the ENGINE's shading preset reads it that way when the material's BaseColor slot is a
     *   Cube texture (the slot's kind selects the samplerCube variant; a Cube slot without this channel has no
     *   direction to sample with). A program of your own may read the same three numbers as a volume coordinate
     *   instead.
     * - The defaults state the WHOLE buffer; stating a vertex range states an arena's segment (see
     *   setPositions for the units).
     *
     * @param texcoords    Coordinate scalars to read (three floats per vertex), or null for an empty channel.
     * @param first_vertex First vertex of this geometry's segment.
     * @param vertex_count Vertices in the segment, or 0 for the rest of @p texcoords from @p first_vertex.
     */
    void setTexcoords3(sptr<const vn::Buffer<float>> texcoords, std::size_t first_vertex = 0u, std::size_t vertex_count = 0u);

    /** @brief Returns whether the texcoord slot (location kTexCoordLocation) holds a channel.
     *
     * @return true when coordinates are attached.
     */
    bool hasTexcoords() const;

    /** @brief Gets the number of vertices the texcoord slot covers (0 when it holds no channel).
     *
     * @return The vertex count of the texcoord channel.
     */
    std::size_t texcoordCount() const;

    /** @brief Gets the WIDTH of the texcoord slot: 2 (setTexcoords2), 3 (setTexcoords3), 0 when empty.
     *
     * @return Scalar components per vertex.
     */
    std::uint32_t texcoordComponents() const;

    /** @brief Sets the per-vertex colours (location kColorLocation), FOUR scalars per vertex (linear RGBA).
     *
     * @details
     * - Optional: a geometry without colours is drawn WITHOUT a colour attribute (the shading does not fetch
     *   one), which is not the same thing as a channel of white — a null buffer or an empty one both mean
     *   absent.
     * - The values are LINEAR light, like every colour this module accepts (see AttachmentPolicy). The fourth
     *   component is deliberately NOT an opacity input: opacity belongs to the drawable (`Node::opacity`,
     *   collected into `DrawItem::opacity`), so one geometry's vertex alpha cannot leak into another drawable
     *   that shares the same stream - the shading stage modulates the albedo by rgb only (see `builtin_forward.frag`).
     * - The defaults state the WHOLE buffer; stating a vertex range states an arena's segment (see
     *   setPositions for the units).
     *
     * @param colors       Colour scalars to read (four floats per vertex), or null for an empty channel.
     * @param first_vertex First vertex of this geometry's segment.
     * @param vertex_count Vertices in the segment, or 0 for the rest of @p colors from @p first_vertex.
     */
    void setColors(sptr<const vn::Buffer<float>> colors, std::size_t first_vertex = 0u, std::size_t vertex_count = 0u);

    /** @brief Returns whether the colour slot (location kColorLocation) holds a channel.
     *
     * @return true when colours are attached.
     */
    bool hasColors() const;

    /** @brief Gets the number of vertices the colour slot covers (0 when it holds no channel).
     *
     * @return The vertex count of the colour channel.
     */
    std::size_t colorCount() const;

    /** @brief Adds a draw of this geometry's data (see Primitive).
     *
     * @details
     * - A geometry with no primitives draws NOTHING, so a plain single-draw mesh is a geometry with one
     *   entry - the overwhelming case, and the one whose per-draw numbers (index span, topology) used to
     *   live on the geometry itself. Material and program stay on the geometry as DEFAULTS (see
     *   setMaterial / setProgram); a primitive may state its own.
     * - MINDS THE DEFAULT DRAW. Installing positions already stated a default (non-indexed triangles, see
     *   setPositions), so a host that means "this is THE draw" replaces index 0 with setPrimitive(0, …) or
     *   clears the list first; appending here leaves TWO draws, and the default one is a triangle list over
     *   the whole vertex stream - four of a box's eight triangles mix corners of different faces, which is a
     *   picture nobody can grep for (measured 2026-10-24: a direction box smeared its cube map across the
     *   scene). Appending is for a geometry of SEVERAL parts.
     * - A new draw changes the shape (and the picture), so the call bumps revision() itself and announces the
     *   geometry's content change: a scene memo cannot answer from the list it built before this call.
     * - Order is the draw order of this geometry's parts (the collection sorts the commands it produces
     *   with everything else, so an opaque part is not drawn after a transparent one by accident).
     *
     * @param primitive The draw to append; its index span is resolved lazily (a growing buffer is followed).
     */
    void addPrimitive(Primitive primitive);

    /** @brief Replaces the primitive at @p index (the draw keeps its place in the order).
     *
     * @details
     * - The way to change one part's topology, index span, material or program while a scene runs. A real
     *   change bumps revision() itself (the primitives are part of the shape description) and announces the
     *   geometry's content change; assigning the same draw is a no-op.
     * - An index at or past primitiveCount() is a caller error rather than a silent append: appending is what
     *   addPrimitive is for, and a silent append from a typo'd index is a draw nobody asked for.
     *
     * @param index     Primitive to replace; must be below primitiveCount().
     * @param primitive The new draw.
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     */
    void setPrimitive(std::size_t index, Primitive primitive);

    /** @brief Removes every primitive (the geometry keeps its channels and draws nothing). */
    void clearPrimitives();

    /** @brief Gets one primitive.
     *
     * @param index Primitive index.
     * @return The primitive, or null when @p index is out of range.
     */
    rptr<const Primitive> primitive(std::size_t index) const;

    /** @brief Gets how many draws this geometry is.
     *
     * @return The primitive count (0 = the geometry draws nothing).
     */
    std::size_t primitiveCount() const;

    /** @brief Gets how many triangles draw @p draw assembles from its corners.
     *
     * @details
     * - The same number the picker walks and a triangle tree stores as primitive ids: a triangle list makes one per three
     *   corners (a trailing partial triple is ignored), a strip and a fan make one per corner past the first two, and a
     *   line or point draw makes none.
     * - It is a COUNT, not a query: nothing is built, nothing is cached - which is what lets a consumer decide whether a
     *   draw is worth preparing a tree for (`prepareBvh()`), the threshold being its own policy.
     *
     * @param draw Primitive index; 0 is the ordinary single-draw geometry.
     * @return Triangle count of that draw; 0 for a missing draw, a draw without positions, or a non-triangle topology.
     */
    std::size_t triangleCount(std::size_t draw = 0) const;

    /** @brief Gets every primitive as a view (the draw order).
     *
     * @return A borrowed view; the primitives live in this geometry.
     */
    std::span<const Primitive> primitives() const;

    /** @brief Sets one primitive's instance stream (16 scalars per instance, column-major).
     *
     * @details
     * - The draw, not the geometry, owns the stream: every primitive may carry its own instance set, and
     *   several primitives may point at the same buffer through different slices.
     * - A stream that does not cover whole matrices is refused and leaves the primitive unchanged; a null
     *   slice clears it. The stream's start is the draw's firstInstance.
     * - Adding or replacing a stream changes the draw's shape description, so the call bumps revision() itself
     *   and announces the geometry's content change (bounds and collected commands). Re-stating the same slice is
     *   a no-op; bytes behind it are announced on the buffer (`Buffer::Edit` / `setRevision()`), like every stream.
     * - The shape revision is what a backend rebuilds its geometry row on, and that row is where the stream is
     *   DECLARED: a replaced slice moves the description, so the row follows without a separate call.
     *
     * @param index      Primitive to edit; must be below primitiveCount().
     * @param transforms Instance matrices, or a null slice to clear.
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     * @throws std::invalid_argument when @p transforms does not cover whole 16-scalar matrices.
     */
    void setInstanceTransforms(std::size_t index, BufferSlice<float> transforms);

    /** @brief Limits how many instances one primitive draws from its stream.
     *
     * @details
     * - The count is a draw parameter (nothing is uploaded), but it is part of the primitive the shape description
     *   carries: an accepted change bumps revision() itself, and re-stating the current count is a no-op.
     *
     * - The stored value is the authored instance LIMIT; it is clamped to the stream's capacity only when read, so
     *   a later stream growth cannot raise the limit. Changing the limit is a primitive value change even when the
     *   current capacity hides the difference.
     *
     * @param index Primitive to edit; must be below primitiveCount().
     * @param count Instance limit; clamped to the stream's capacity at read time.
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     */
    void setInstanceCount(std::size_t index, std::size_t count);

    /** @brief Draws every instance one primitive's stream holds again.
     *
     * @details
     * - Accepted and a change to the primitive value: bumps revision() itself; clearing a count that is not set is a
     *   no-op.
     *
     * @param index Primitive to edit; must be below primitiveCount().
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     */
    void clearInstanceCount(std::size_t index);

    /** @brief Clears one primitive's instance stream (it becomes a plain draw).
     * @param index Primitive to edit; must be below primitiveCount().
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     */
    void clearInstanceTransforms(std::size_t index);

    /** @brief Gets this geometry's default material.
     *
     * @details
     * - A GEOMETRY-LEVEL default, not "the first draw's material": every primitive that states no
     *   material of its own uses this one. A primitive's own material (Primitive::material) overrides it.
     * - An empty binding means the geometry states none, so its primitives inherit the nearest StateNode's.
     *
     * @return The default material, or an empty binding when this geometry inherits.
     */
    MaterialBinding material() const;

    /** @brief Sets this geometry's default material (the one primitives without their own use).
     *
     * @details
     * - This is NOT a batch write over the primitives: a primitive that states its own material keeps it.
     *   To change one draw, copy its primitive and call setPrimitive; to shade every draw, set this default
     *   and clear the per-primitive overrides that should follow it.
     * - The change announces the geometry's content, so a scene memo cannot serve commands shaded with the
     *   old value. It does NOT move revision(): a geometry-level default is not part of the shape description
     *   (a primitive's own material is, and setPrimitive moves it).
     *
     * @param material Material to use as the default, or an empty binding to inherit from the nearest StateNode again.
     */
    void setMaterial(MaterialBinding material);

    /** @brief Gets this geometry's default program (a primitive's own program overrides it).
     *
     * @return The default program, or an empty handle when this geometry inherits (StateNode, then the pass).
     */
    sptr<ShaderProgram> program() const;

    /** @brief Sets this geometry's default program (the one primitives without their own use).
     *
     * @details
     * - This is NOT a batch write over the primitives: a primitive that states its own program keeps it.
     *   The change announces the geometry's content, so a scene memo cannot serve commands compiled with the
     *   old program. It does NOT move revision(): a geometry-level default is not part of the shape description.
     *
     * @param program Program to use as the default, or nullptr to inherit again.
     */
    void setProgram(sptr<ShaderProgram> program);

    /** @brief Gets the revision of this geometry's SHAPE (the value description() builds).
     *
     * @details
     * - MOVED BY THE SHAPE SETTERS THEMSELVES: `addBuffer` / `removeBuffer`, the canonical channel setters
     *   (`setPositions` / `setNormals` / `setTexcoords2` / `setTexcoords3` / `setColors`), `addPrimitive` /
     *   `setPrimitive` / `clearPrimitives`, and the per-primitive instance setters move it once when they change
     *   what @ref description() would build. A call that changes nothing (re-stating the same channel, assigning
     *   the same primitive, removing an absent channel, clearing an unset count or slice) leaves it alone.
     *   `setMaterial()` / `setProgram()` state geometry-level DEFAULTS that the shape description does not
     *   contain: they announce the content change and leave this number alone. A primitive's own material,
     *   program and instance parameters ARE part of the description, so `setPrimitive` moves it for them.
     * - `setRevision()` / `bumpRevision()` remain as the explicit escape hatch for an out-of-band shape report
     *   (for example a host mirroring a model's version). A setter afterwards bumps from whatever value that
     *   report left.
     * - This number is NOT about bytes, and it is NOT a fallback for a buffer that was never announced:
     *   the renderer re-uploads a stream when the STREAM's own buffer announces (`Buffer::Edit`; `setRevision()`
     *   is only for writes made outside the buffer), and treats bytes nobody announced as unchanged (an upload's
     *   identity includes that revision). What this number drives is the DESCRIPTION: a backend rebuilds the
     *   geometry's fact row (layout, channel set, counts) when it moves, and by doing so picks up a replaced
     *   buffer, a new slice or an added channel.
     * - The counter is only ever COMPARED, so one bump per setter is all a consumer needs: several edits between
     *   two frames need no batching, because the frame reads the value the last one left.
     *
     * @return Revision counter (starts at 0).
     */
    std::uint64_t revision() const;

    /**
     * @brief Gets this geometry's shape as an immutable value, cached per revision.
     *
     * @details
     * - The ONE conversion from the authored object to what a render side describes streams from: channels (location,
     *   buffer, slice, stride) and primitives (topology, index span, instance stream, shading). Everything it holds is
     *   a HANDLE or a value, so the two sides share no mutable state.
     * - Cached and keyed by revision(): two calls in the same revision return the same object, which is what lets a
     *   backend key its rows by the description and rebuild nothing on a steady frame. A shape edit that moved
     *   revision() produces a new description (a new identity) on the next call.
     * - It does NOT move revision() and does not announce anything: it is a read.
     *
     * @note
     * - TWO ENGINES MAY DESCRIBE ONE GEOMETRY AT THE SAME TIME: everything it holds is a handle or a value, and the
     *   lazy cache is guarded by a shared lock, so a second reader either finds the built value or waits for the one
     *   builder. That is what makes "two engines share content" (ADR-2026-11-15-device-is-a-pool-sessions-own-frames)
     *   hold on the content side too; the TSan gate found the unguarded cache (2026-11-16).
     *
     * @warning
     * - Shape EDITS stay the owning thread's: a setter, `setRevision` / `bumpRevision` and the declaration writes are
     *   content-thread acts, exactly as before. The lock protects the cache, so describing is safe beside another
     *   reader - not beside an edit.
     *
     * - THREAD [ANY-THREAD LOCKED]: measures, compares and builds under the description cache's lock, so concurrent
     *   readers of one revision share the one immutable value; shape edits remain content-thread acts.
     *
     * @return The description for the current revision (never null).
     */
    sptr<const GeometryDescription> description() const;

    /**
     * @brief Gets the description this geometry already published, WITHOUT building one - null when the revision moved
     *        since it was built.
     *
     * @details
     * - THE READ-ONLY FACE of description(): it answers the value the cache holds, and never measures into it or builds
     *   one, so a caller that must not write the cache (and must not pay for a description it may be about to drop)
     *   asks this.
     * - The consumer is the release path: `RenderDevice::releaseContent(Geometry)` names the entry this object already
     *   left, which is the cached value - a revision nobody has described has nothing resident to release.
     *
     * - THREAD [ANY-THREAD LOCKED]: reads the cache under its lock and never builds into it.
     *
     * @return The value built for the current revision, or null when the revision moved since it was built.
     */
    sptr<const GeometryDescription> cachedDescription() const noexcept;

    /** @brief Reports an explicit shape revision (the escape hatch; the shape setters already announce themselves).
     *
     * @details
     * - The shape setters bump the revision themselves (see revision()); this call is for a shape report made
     *   outside them, for example a host mirroring an external model version. Reporting a higher value moves the
     *   counter and announces the geometry's content change in one call; reporting the current value is a no-op.
     * - IT IS NOT HOW BYTES ARE ANNOUNCED. An edit in place is announced on the buffer that holds the
     *   bytes (`Buffer::Edit`; `setRevision()` only for writes made outside the buffer), and that is the only
     *   announcement the upload cache listens to; a host that edits bytes and calls this instead will keep drawing
     *   the bytes it uploaded first, because the renderer never compares bytes itself and has no fallback from this
     *   number.
     * - The counter is only ever COMPARED, so nothing breaks if it jumps.
     *
     * @param revision Revision to report; must not be lower than revision().
     * @throws std::invalid_argument when @p revision would move the revision backwards.
     */
    void setRevision(std::uint64_t revision);

    /** @brief Advances the shape revision by one and announces the content change (the explicit shape report).
     *
     * @details
     * - The safe spelling of `setRevision(revision() + 1)` for an out-of-band shape report: one call reports the
     *   edit, and the counter cannot be LOWERED by arithmetic, so the "treat it as monotonic" rule needs no
     *   remembering (see setRevision). The shape setters already do this when they change what description()
     *   builds, so a caller needs it only for a change they could not see (see revision()).
     */
    void bumpRevision() noexcept;

    /** @brief Gets the vertex count.
     *
     * @return Number of vertices (the position buffer at location 0).
     */
    std::size_t vertexCount() const;

    /** @brief Computes the LOCAL-space bounding box of this leaf's vertex data.
     *
     * @details
     * - The bound of the location-0 positions in the leaf's OWN frame: no enclosing transform node
     *   contributes. A collection pass that already accumulates world matrices uses this plus
     *   `Aabb::transformed()` instead of boundingBox(), which would re-walk the parent chain once per leaf per
     *   pass - the two spellings are equal by construction and a test pins it.
     *
     * @return Local-space AABB of this geometry's data (empty when no positions are set).
     */
    Aabbd localBounds() const;

    /** @brief Computes the world-space bounding box of this leaf.
     *
     * @details
     * - The bound of the location-0 positions (local data box) transformed by the enclosing transform
     *   chain; empty when no positions are set.
     * - The LOCAL box is computed once per data revision and remembered (see localBoundsCache_), because a
     *   collection pass asks every geometry for its bound on every frame it has to walk the tree (a moving
     *   camera fills the frame memo for nothing) and the box costs a pass over every vertex. The keys are
     *   the stream it was computed FROM (the positions buffer, its revision, the segment) plus this
     *   geometry's own revision - the writer announces an edit, and a consumer of the announced revision
     *   may cache what it derived from it.
     *
     * @return World-space AABB of this geometry's data, over the visible instance placements of its
     *         primitives.
     */
    Aabbd boundingBox() const override;

    /** @brief Gets this geometry's data box in its own frame (the box a parent unions).
     *
     * @details
     * - The polymorphic form of localBounds(): a Group asks every child for its OWN frame, which is why a
     *   moved subtree invalidates only its ancestors. Geometry answers its data box placed by each
     *   primitive's visible instances; a container answers its children's union.
     * - Only the ENGINE's exact Geometry answers here. A subclass may place itself differently through its
     *   own boundingBox(), so it returns nullopt and the walk falls back to world space (the legacy contract).
     *
     * @return The local box (possibly empty) for an exact Geometry; nullopt for a subclass that answers only in
     *         world space.
     */
    std::optional<Aabbd> subtreeBounds() const override;

    /** @brief Gets how many times this geometry's local data box was computed.
     *
     * @details
     * - The witness of the cache above: a steady scene's geometry computes it once and then answers every
     *   frame from it, so a count that keeps rising while nothing announces a change means the key is too
     *   strict (a stream identity that changes on its own) and the vertex scan is back on the per-frame
     *   path.
     *
     * @return Number of times the location-0 positions were scanned to derive the local box.
     */
    std::uint64_t localBoundsComputationCount() const noexcept;

    /** @brief Builds (or shares) draw @p draw's triangle tree and reports whether that draw has one.
     *
     * @details
     * - A DRAW is the unit: its index span, topology and the geometry's position channel are one triangle stream, so
     *   one tree. A geometry of several parts therefore holds one tree per triangle part, not one tree for all of it.
     * - It is a CACHE, like localBounds(): the tree is derived from data the geometry already holds, is keyed by the
     *   exact stream it was built from, and is never content of its own. Call it before an interaction starts to pay
     *   the build cost there (SAH construction is milliseconds on a large mesh) instead of inside the first pick.
     * - Prepared twice on an unchanged draw, the second call returns true and builds nothing. Two draws over the SAME
     *   index run share one tree: the second call finds the first draw's key and takes that handle (one reference
     *   count, no second tree).
     * - Only a TRIANGLE topology has a tree (see isTriangleTopology): a line, line-strip or point draw returns false
     *   and holds none, because there is no triangle stream to index. An empty draw returns false too.
     *
     * @note A tree that is never prepared costs nothing and changes nothing: picking walks the triangles linearly,
     *       exactly as it did before trees existed.
     * @note The tree this builds is SEALED (`Bvh::seal()`): it is a cache of the draw's bytes, and a draw whose bytes
     *       change gets a new tree rather than an updated one - so the per-primitive volumes the build needed are
     *       dropped instead of staying resident. That is what makes a coarse leaf pay twice: fewer nodes AND no box per
     *       triangle.
     * @note @p builder applies when a tree is BUILT. A draw that already holds one for exactly its bytes answers true
     *       without rebuilding, so the granularity of an existing tree is the one it was built with.
     *
     * @param draw    Primitive index; 0 is the ordinary single-draw geometry.
     * @param builder Build parameters; the default is @ref pickTreeBuilder() (a coarse leaf, see @ref
     *                kPickTreeLeafSize).
     * @return true when draw @p draw holds a usable tree afterwards.
     */
    [[nodiscard]]
    bool prepareBvh(std::size_t draw = 0, const vn::geom::spatial::BvhBuilder& builder = pickTreeBuilder());

    /** @brief Gets draw @p draw's tree, or null when it has none for the bytes it draws NOW.
     *
     * @details
     * - The lookup is CONST and never builds: a caller that wants the build to happen calls prepareBvh().
     * - A cached tree is returned only while its KEY still matches the draw's stream - the positions buffer and its
     *   revision, the segment, the index buffer and its revision, the slice, the topology and this geometry's revision.
     *   A geometry whose data moved therefore answers null until prepareBvh() runs again, instead of handing back a
     *   tree that describes triangles nobody draws any more.
     * - The pointer is borrowed from this geometry. It stays valid while the geometry publishes it and is safe to read
     *   concurrently (a built tree is immutable), but it must not outlive a concurrent prepareBvh() on the same draw.
     * - A null pointer is the whole answer to "may I use a tree": the mesh frame spells the same question as an EMPTY
     *   tree plus hasBvh() (a mesh has one tree that may be unbuilt; a geometry has one slot per draw that may be
     *   absent), and Geometry::hasBvh() is the pointer's named form for callers that want the yes/no.
     *
     * @param draw Primitive index; 0 is the ordinary single-draw geometry.
     * @return The tree, or null when none is prepared for the current stream.
     */
    rptr<const Bvh> bvh(std::size_t draw = 0) const;

    /** @brief Gets whether draw @p draw has a tree for the bytes it draws now.
     *
     * @details
     * - Exactly `bvh(draw) != nullptr`, named the way Mesh::hasBvh() names it: the two frames ask one question, and a
     *   caller moving between them should not have to switch spelling. Nothing is built here.
     *
     * @param draw Primitive index; 0 is the ordinary single-draw geometry.
     * @return true when the draw holds a tree that still describes its current stream.
     */
    bool hasBvh(std::size_t draw = 0) const;

    /** @brief Adopts @p tree as draw @p draw's tree when it describes that draw's stream.
     *
     * @details
     * - The door for a caller that already has a tree over exactly these triangles - the Shape -> Geometry bridge
     *   hands over the mesh's tree, and a restored model hands over a stored one. It SHARES the object (one reference
     *   count); it does not copy a node, and it does not take a tree by value the way Mesh::setBvh() stores one.
     * - The tree is stamped with the draw's CURRENT key, so the ordinary invalidation rule applies unchanged: once the
     *   draw's stream moves, bvh() stops returning it. Adoption cannot outlive the bytes it describes.
     * - Only the COUNT is checked (one primitive per triangle, ids in triangle order), not the geometry of every leaf:
     *   the caller vouches for the triangles, as Mesh::setBvh() does. The count check is what catches a tree built
     *   over a different stream.
     *
     * @param draw Primitive index; 0 is the ordinary single-draw geometry.
     * @param tree A built tree with one primitive per triangle, in triangle order.
     * @throws std::out_of_range when @p draw is not a primitive of this geometry.
     * @throws std::invalid_argument when @p tree is null or unbuilt, when draw @p draw is not a triangle stream, or
     *         when the tree's primitive count is not that draw's triangle count; the draw's previous tree is kept.
     */
    void adoptBvh(std::size_t draw, std::shared_ptr<const Bvh> tree);

    /** @brief Drops every prepared tree this geometry holds (the data and the primitives are untouched).
     *
     * @note The whole geometry, not one draw: a per-draw release has no consumer, while a geometry is where a caller works
     *       when it is about to change everything its draws read.
     * @note The same operation Mesh::clearBvh() is for the mesh frame - dropping the CACHE, not the bytes it was derived
     *       from - which is why it carries the same name.
     */
    void clearBvh();

    /** @brief Gets how many exact triangle tests the ray picker has run against this geometry.
     *
     * @details
     * - The witness of the tree cache: a pick over a prepared draw tests the candidates the tree hands it, a pick
     *   over an unprepared one tests every triangle. A count that stays as large as the triangle count after
     *   prepareBvh() means the tree is not being consulted.
     * - Read-only on purpose. The write side is the picker's (`GeometryPickStats`, a friend defined by RayIntersection):
     *   a diagnostic moves only by the code whose work it counts, so a caller cannot make the number mean nothing.
     *
     * @return Triangle intersection tests performed so far (0 before the first pick).
     */
    std::uint64_t triangleTestCount() const noexcept;

  public:
    /** @brief The index stream's type: a segment of an index buffer.
     *
     * @details
     * - The SAME structure an attribute channel is described by, minus the stride (an index run is a run of
     *   elements, not of vertices), which lets a consumer treat a geometry's streams alike. It is NOT a
     *   channel: a channel is a shader INPUT (per-vertex, with a stride); this is the TOPOLOGY the vertex
     *   fetch is indexed by, which no shader ever sees.
     * - A primitive holds one as `Primitive::indices`: `.span()` is the drawn run, `.begin()` its first
     *   element, `Primitive::indexCount()` its size, `.values` its buffer - one segment, no second state to
     *   keep in step.
     */
    using IndexStream = BufferSlice<std::uint32_t>;

    /** @brief The vertex attribute location that carries per-vertex colours.
     *
     * @details
     * - The VALUE is the shader ABI's (`attributeLocation(VertexAttribute::Color)`, see ShaderAbi.hpp): the
     *   engine's stages declare a `vec4` there and the backend binds the array as its colour stream, so the
     *   number is a fact both sides read rather than a convention.
     * - It is a CANONICAL location: a custom channel must not take it (see AttributeChannel).
     */
    static constexpr std::uint32_t kColorLocation = attributeLocation(VertexAttribute::Color);

    /** @brief The vertex attribute location that carries texture coordinates.
     *
     * @details
     * - A WIDTH, never a use: two scalars per vertex (`setTexcoords2`, `R32G32_SFLOAT`) or three
     *   (`setTexcoords3`, `R32G32B32_SFLOAT`), one location either way. What the numbers mean belongs to
     *   the sampler - the engine's preset reads three as a cube direction; a program of your own may read
     *   them as a volume coordinate.
     * - The VALUE is the shader ABI's (`attributeLocation(VertexAttribute::TexCoord0)`, see ShaderAbi.hpp),
     *   not a number written here: the built-in shaders declare the attribute where the ABI says, and the
     *   backend binds the vertex array under the ABI's name for that role (`vn_TexCoord0`). One
     *   definition, so the two sides cannot drift apart.
     * - The ABI reserves this slot (rather than taking the next free location) so it cannot collide with a
     *   forwarded custom channel, which keeps its own source location. Positions, normals and colour are
     *   the ABI's as well, and the backend forwards custom channels as `vn_Attribute{location}` from
     *   location 3 upward - so a custom channel must NOT use a canonical location.
     */
    static constexpr std::uint32_t kTexCoordLocation = attributeLocation(VertexAttribute::TexCoord0);

  private:
    /**
     * @brief What the local data box was computed from, and the box itself.
     *
     * Keyed by the exact positions stream (`detail::ChannelStreamIdentity`): a buffer edit announces on the buffer's
     * revision, so a box computed from old bytes is never served for new ones. The geometry's own shape revision is
     * NOT part of the key: changing a primitive or an unrelated channel does not change the positions stream.
     */
    struct LocalBoundsCache {
        detail::ChannelStreamIdentity identity{}; // Positions stream the box was computed from.
        Aabbd                          box{};      // The box that stream describes.
        bool                           valid{ false }; // False until something was computed.
    };

    /**
     * @brief One draw's tree cache slot: the tree and the exact stream identity it was proved to describe.
     *
     * @details
     * - The key is `detail::DrawStreamIdentity` (the same value the scene-owned `DerivedStreamCache` keys by): the
     *   position stream, the index stream and the topology. The geometry's own shape revision is NOT part of it:
     *   editing an unrelated channel or a primitive's material does not change the triangles this tree describes.
     * - A key that does not match means "no tree", never "an old tree": a null tree is an empty slot.
     */
    struct TriangleTreeSlot {
        detail::DrawStreamIdentity  key{};
        std::shared_ptr<const Bvh> tree{};
    };

    /**
     * @brief Applies @p mutate to a COPY of primitive @p index, then stores it through setPrimitive().
     *
     * @details
     * - The shared frame of the per-primitive mutators that write back through setPrimitive() (the instance-count
     *   setters and clearInstanceTransforms): the range check, the copy-modify-write-back shape, and setPrimitive()'s
     *   no-op rule.
     *
     * @param index  Primitive to edit; must be below primitiveCount().
     * @param mutate Edit applied to the copy.
     * @throws std::out_of_range when @p index is at or past primitiveCount().
     */
    template <typename Mutate>
    void updatePrimitive(std::size_t index, Mutate&& mutate)
    {
        if (index >= primitives_.size()) {
            throw std::out_of_range("Geometry::updatePrimitive: primitive index out of range");
        }
        Primitive updated = primitives_[index];
        mutate(updated);
        setPrimitive(index, std::move(updated));
    }

    /**
     * @brief Reads the identity of draw @p draw's triangle stream.
     *
     * @param draw Primitive index.
     * @return The identity, or `std::nullopt` when the draw is not a triangle draw with usable positions.
     */
    std::optional<detail::DrawStreamIdentity> triangleIndexKey(std::size_t draw) const;

    /// The picker's write half of triangleTestCount() (defined by RayIntersection.cpp): the counter moves only from the
    /// code that runs the tests, so the public surface is a read-only witness.
    friend struct GeometryPickStats;

    std::map<std::uint32_t, AttributeChannel> attributes_;
    /// The draws this geometry's data is. Each primitive's index span is a SEGMENT of a buffer (see
    /// BufferSlice), so an index arena's slicing rules — an offset past the end clamps, a count of 0 is
    /// "the rest", the length follows the buffer as it grows — are the same rules a vertex channel obeys.
    std::vector<Primitive> primitives_;
    /// One tree slot per primitive, in the same order (see prepareBvh). Mutable for the same reason as
    /// local_bounds_: a tree is derived from the streams above and a const lookup may remember it.
    mutable std::vector<TriangleTreeSlot> triangle_trees_;
    /// Witness of the tree cache: exact triangle tests the picker has run (see triangleTestCount).
    mutable std::uint64_t triangle_tests_ = 0;
    /// The leaf's default material/program: a primitive's own value overrides it, and an empty default
    /// inherits from the nearest StateNode (see Scene.cpp's fold).
    MaterialBinding material_;
    sptr<ShaderProgram> program_;
    std::uint64_t    revision_ = 0;
    // Mutable because boundingBox() is const and the cache is a pure function of the keys above: the
    // collection is single-threaded by contract (see Node/Scene), so remembering a derived value while
    // reading is not a data race between engine threads.
    mutable LocalBoundsCache local_bounds_;
    mutable std::uint64_t    local_bounds_computations_ = 0;
    /// The shape as a shared immutable value, rebuilt only when revision_ moves (see description()). Mutable for the
    /// same reason as local_bounds_: reading a derived value while keeping it is not a write to the geometry. The
    /// cache is what lets two engines describe one geometry at the same time and get ONE value (see
    /// detail::DescriptionCache); it does not guard the authored content - a shape edit remains the owning thread's
    /// act (graphics-threading.md C22).
    mutable detail::DescriptionCache<GeometryDescription> description_;
};

/**
 * @brief Packs a typed Vec3 run into the scalar buffer a geometry attribute reads.
 *
 * @details
 * - For a caller that holds typed vertices - an axis gizmo, an overlay, a point cloud - and has no buffer
 *   to share: the vertices are packed into one, `kVec3Components` floats per element, here rather than at
 *   every call site.
 *
 * @param vertices Vertices to pack (xyz per element).
 * @return Buffer owning the packed scalars (three per vertex).
 */
VN_GRAPHICS_API sptr<Buffer<float>> packAttribute(std::span<const vn::math::Vec3f> vertices);

/**
 * @brief Packs a typed Vec2 run into the scalar buffer a geometry attribute reads.
 *
 * See the Vec3 overload for why this exists.
 *
 * @param vertices Vertices to pack (uv per element).
 * @return Buffer owning the packed scalars (two per vertex).
 */
VN_GRAPHICS_API sptr<Buffer<float>> packAttribute(std::span<const vn::math::Vec2f> vertices);

/**
 * @brief Packs an index run into the buffer a geometry's index stream reads.
 *
 * The index counterpart of packAttribute(): for a caller that holds a plain index array and no buffer.
 *
 * @param indices Index values to pack (three per triangle).
 * @return Buffer owning the copied indices.
 */
VN_GRAPHICS_API sptr<Buffer<std::uint32_t>> packIndices(std::span<const std::uint32_t> indices);

/**
 * @brief Builds a Geometry from a triangle-mesh shape or an analytic primitive.
 *
 * @details
 * - A MESH shares its positions, normals, texture coordinates AND indices with the geometry - the geometry
 *   reads the mesh's own buffers, so the vertex data exists once in memory.
 * - An analytic primitive (`vn::models::Primitive`) owns no vertices, so it is triangulated at this boundary
 *   (`tessellateSolid`) and the resulting mesh is shared exactly like a mesh shape's would be; the consumer therefore
 *   keeps the geometry, not the temporary mesh. An unusable primitive yields null.
 * - A `LineMesh` becomes a `Topology::Lines` primitive sharing its channels; it carries no triangle tree because it
 *   has no surface to index. Shapes beyond meshes and primitives (a B-rep solid, a point cloud, ...) are not
 *   convertible here and yield null; a structured B-rep projection (`vn::brep::tessellateToAssembly()`, used by
 *   BrepStudio) yields a generic `models::Model` whose bounded face/edge chunk entries `sceneFromModel()` turns into
 *   one ordinary geometry leaf per placed entry. This is the bridge that lets Shape live purely in the geometry
 *   module while Geometry stays vertex-data only.
 *
 * @note
 * - This is the ONLY Shape -> Geometry conversion: Geometry has no setShape(), because a setter named after
 *   a property it never retains is misleading, and silently emptying an existing geometry when handed a
 *   shape it cannot convert loses data with no way to report it. To (re)fill an existing geometry, use the
 *   per-channel setters (setPositions / setNormals / setTexcoords2 / setTexcoords3) plus setPrimitive for
 *   the draw's topology and index span, which leave custom attribute channels alone.
 *
 * @param shape Shape to convert.
 * @return Filled geometry, or null for unsupported shapes or invalid input.
 */
VN_GRAPHICS_API sptr<Geometry> geometryFromShape(const vn::models::Shape& shape);

VN_GRAPHICS_NS_END
