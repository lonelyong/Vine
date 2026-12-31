#pragma once

#include <vine/models/models_global.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

#include <vine/Buffer.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Types.hpp>
#include <vine/math/Vector2.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/math/Vector4.hpp>

#include <vine/geom/spatial/Aabb.hpp>
#include <vine/geom/spatial/Bvh.hpp>
#include <vine/geom/spatial/BvhBuilder.hpp>
#include <vine/geom/spatial/TriangleBvh.hpp>
#include <vine/models/Array.hpp>
#include <vine/models/Shape.hpp>
#include <vine/Ptr.hpp>

VN_MODELS_NS_BEGIN

/**
 * @brief Polygonal mesh attributes, stored as float in the mesh's own local space.
 *
 * @details
 * - A mesh owns its vertex attributes and its optional corner indices; it deliberately states no face topology (that
 *   belongs to TriangleMesh, QuadMesh and MixedMesh).
 * - Every attribute is optional and independent. A channel is USED only when it holds exactly one entry per vertex: a
 *   normal, texture-coordinate or colour array whose length disagrees with the positions is dropped by the consumers
 *   instead of being re-indexed, and isValid() does not treat it as an error.
 * - A mesh is built one way only: fill arrays, then set them once
 *   (setPositions(), setNormals(), setTexcoords(), setColors(), setIndices()). There is no incremental append that could
 *   grow one channel and leave the others behind.
 * - A channel setter announces its own edit: replacing a channel with different content or a different buffer bumps
 *   `revision()` once, while an array setter that packs to the stored bytes or an adoption of the same buffer is a
 *   no-op that keeps the current buffer and caches. Bytes written in place are announced on their own buffer
 *   (`Buffer::edit()`), not on the mesh revision. The name is diagnostics, not content, so setName() does not move it.
 * - The channel handles are `sptr<const Buffer<T>>`: a mesh REPLACES a channel, it never writes through one. A
 *   writer that edits bytes in place owns its own mutable handle and announces with `Buffer::edit()` - which is
 *   also why the buffers it shares with a geometry can change under that geometry.
 * - Adopting a published buffer is a state call, not a hint: a null or mis-sized buffer is a caller error and throws
 *   `std::invalid_argument` instead of returning a failure code.
 * - The optional triangle tree is a cache in the same sense as the box: it describes the stored triangles, holds no
 *   identity, and is dropped by every setter that changes them.
 *
 * @warning
 * - The spans returned by positions(), normals(), texcoords(), colors() and indices() borrow the storage: any setter
 *   invalidates them.
 * - A mesh that names corners with indices keeps the vertices it already holds; the ones the indices do not name stay
 *   stored and are no longer drawn.
 */
class Mesh : public Shape {
    VN_OBJECT_META(Mesh, Shape);

  public:
    using Scalar = float;
    using Vec2   = vn::math::Vec2f;
    using Vec3   = vn::math::Vec3f;
    using Vec4   = vn::math::Vec4f;
    using Aabb   = vn::geom::spatial::Aabbf;
    /// The tree keeps `double` bounds while the vertices stay `float`: every consumer queries with a `Rayd`, and
    /// narrowing that ray to float would drop a small leaf box far from the origin, while widening the stored floats
    /// into double boxes is exact (see bvh()).
    using Bvh    = vn::geom::spatial::Bvh<double>;

    static constexpr std::uint32_t kVec3Components = 3u;
    static constexpr std::uint32_t kVec2Components = 2u;
    static constexpr std::uint32_t kVec4Components = 4u;

  protected:
    /**
     * @brief Constructs an empty mesh that reports @p type.
     *
     * @details
     * - The tag is handed to `Shape`, which writes it once; a mesh subclass states its own and nothing else, so
     *   `shapeType()` cannot disagree with the class that was constructed.
     *
     * @param type The concrete tag of the mesh type being constructed.
     */
    explicit Mesh(ShapeType type)
      : Shape(type)
      , positions_(makeBuffer(std::vector<float>{}))
      , normals_(makeBuffer(std::vector<float>{}))
      , texcoords_(makeBuffer(std::vector<float>{}))
      , colors_(makeBuffer(std::vector<float>{}))
      , indices_(makeBuffer(std::vector<std::uint32_t>{}))
    {}

  public:
    /**
     * @brief Returns the borrowed vertex positions.
     *
     * @return View over positions; invalidated if the mesh storage grows or is replaced.
     */
    std::span<const Vec3> positions() const
    {
        return asVec3(positions_->view());
    }

    /**
     * @brief Returns the borrowed per-vertex normals.
     *
     * @return View over normals, empty when unset.
     */
    std::span<const Vec3> normals() const
    {
        return asVec3(normals_->view());
    }

    /**
     * @brief Returns the borrowed per-vertex texture coordinates.
     *
     * @return View over texture coordinates, empty when unset.
     */
    std::span<const Vec2> texcoords() const
    {
        return asVec2(texcoords_->view());
    }

    /**
     * @brief Returns the borrowed per-vertex linear RGBA colours.
     *
     * @return View over colours, empty when unset.
     */
    std::span<const Vec4> colors() const
    {
        return asVec4(colors_->view());
    }

    /**
     * @brief Returns the shared position storage.
     *
     * @return Buffer containing three float scalars per vertex.
     */
    [[nodiscard]]
    sptr<const Buffer<float>> positionsBuffer() const
    {
        return positions_;
    }

    /**
     * @brief Returns the shared normal storage.
     *
     * @return Buffer containing three T scalars per vertex, empty when unset.
     */
    [[nodiscard]]
    sptr<const Buffer<float>> normalsBuffer() const
    {
        return normals_;
    }

    /**
     * @brief Returns the shared texture-coordinate storage.
     *
     * @return Buffer containing two T scalars per vertex, empty when unset.
     */
    [[nodiscard]]
    sptr<const Buffer<float>> texcoordsBuffer() const
    {
        return texcoords_;
    }

    /**
     * @brief Returns the shared colour storage.
     *
     * @return Buffer containing four linear RGBA T scalars per vertex, empty when unset.
     */
    [[nodiscard]]
    sptr<const Buffer<float>> colorsBuffer() const
    {
        return colors_;
    }

    /**
     * @brief Returns the borrowed vertex indices.
     *
     * @return Index view; empty when the mesh uses sequential vertices.
     */
    std::span<const std::uint32_t> indices() const
    {
        return indices_->view();
    }

    /**
     * @brief Returns the shareable vertex-index buffer.
     *
     * @return Index buffer, or null when the mesh uses sequential vertices.
     */
    [[nodiscard]]
    sptr<const Buffer<std::uint32_t>> indicesBuffer() const
    {
        return hasIndices() ? indices_ : nullptr;
    }

    /**
     * @brief Reports whether the mesh uses indexed vertices.
     *
     * @return true when the index buffer is non-empty.
     */
    bool hasIndices() const noexcept
    {
        return !indices_->empty();
    }

    /**
     * @brief Replaces the vertex indices; an empty array selects sequential vertices.
     *
     * @note
     * - Switching to indices does not remove the vertices already stored: those the new indices do not name stay in
     *   the position storage and are no longer drawn.
     * - The corners the indices name are what the triangle tree is built from, so replacing them drops a built tree;
     *   the cached box is unaffected because no position moved.
     *
     * @param indices Vertex indices in face-corner order.
     */
    void setIndices(UInt32Array indices)
    {
        if (sameValues(indices_, std::span<const std::uint32_t>(indices))) {
            return;
        }
        indices_ = makeBuffer<std::uint32_t>(std::move(indices));
        bvh_.reset();
        bumpRevision();
    }

    /**
     * @brief Replaces the vertex positions and clears the cached box and tree.
     *
     * @param positions New positions.
     */
    void setPositions(Vec3fArray positions)
    {
        std::vector<float> scalars = packVec3(std::move(positions));
        if (sameValues(positions_, std::span<const float>(scalars))) {
            return;
        }
        positions_ = makeBuffer(std::move(scalars));
        aabb_ = Aabb::empty();
        bvh_.reset();
        bumpRevision();
    }

    /**
     * @brief Replaces the per-vertex normals.
     *
     * @param normals New normals.
     */
    void setNormals(Vec3fArray normals)
    {
        std::vector<float> scalars = packVec3(std::move(normals));
        if (sameValues(normals_, std::span<const float>(scalars))) {
            return;
        }
        normals_ = makeBuffer(std::move(scalars));
        bumpRevision();
    }

    /**
     * @brief Replaces the per-vertex texture coordinates.
     *
     * @param texcoords New texture coordinates.
     */
    void setTexcoords(Vec2fArray texcoords)
    {
        std::vector<float> scalars = packVec2(std::move(texcoords));
        if (sameValues(texcoords_, std::span<const float>(scalars))) {
            return;
        }
        texcoords_ = makeBuffer(std::move(scalars));
        bumpRevision();
    }

    /**
     * @brief Replaces the per-vertex linear RGBA colours.
     *
     * @param colors New colours; an empty array removes the channel.
     */
    void setColors(Vec4fArray colors)
    {
        std::vector<float> scalars = packVec4(std::move(colors));
        if (sameValues(colors_, std::span<const float>(scalars))) {
            return;
        }
        colors_ = makeBuffer(std::move(scalars));
        bumpRevision();
    }

    /**
     * @brief Adopts a published position buffer instead of copying its scalars.
     *
     * @details
     * - The edit path needs this: a triangle deletion keeps every vertex and replaces only the index stream,
     *   so repacking the positions would turn an index-sized edit into a vertex-sized copy.
     * - The buffer is validated (non-null, three scalars per vertex) before it is adopted; a refused buffer throws
     *   and leaves the mesh as it was. Adopting the current handle is a no-op; adopting another handle is a change
     *   even when its bytes agree, because the handle is what a geometry shares.
     * - The cached box and triangle tree describe the old positions, so a successful adoption clears both.
     *
     * @param positions Packed positions, three scalars per vertex; must not be null.
     * @throws std::invalid_argument when @p positions is null or its scalar count is not a multiple of three.
     */
    void setPositionsBuffer(sptr<const Buffer<float>> positions)
    {
        if (positions == nullptr || positions->size() % kVec3Components != 0u) {
            throw std::invalid_argument("Mesh::setPositionsBuffer: positions must hold three scalars per vertex");
        }
        if (positions_ == positions) {
            return;
        }
        positions_ = std::move(positions);
        aabb_      = Aabb::empty();
        bvh_.reset();
        bumpRevision();
    }

    /**
     * @brief Adopts a published normal buffer instead of copying its scalars.
     *
     * @param normals Packed normals, three scalars per vertex; an empty buffer clears the channel.
     * @throws std::invalid_argument when @p normals is null or its scalar count is not a multiple of three.
     */
    void setNormalsBuffer(sptr<const Buffer<float>> normals)
    {
        if (normals == nullptr || normals->size() % kVec3Components != 0u) {
            throw std::invalid_argument("Mesh::setNormalsBuffer: normals must hold three scalars per vertex");
        }
        if (normals_ == normals) {
            return;
        }
        normals_ = std::move(normals);
        bumpRevision();
    }

    /**
     * @brief Adopts a published texture-coordinate buffer instead of copying its scalars.
     *
     * @param texcoords Packed texture coordinates, two scalars per vertex; an empty buffer clears the channel.
     * @throws std::invalid_argument when @p texcoords is null or its scalar count is not a multiple of two.
     */
    void setTexcoordsBuffer(sptr<const Buffer<float>> texcoords)
    {
        if (texcoords == nullptr || texcoords->size() % kVec2Components != 0u) {
            throw std::invalid_argument("Mesh::setTexcoordsBuffer: texcoords must hold two scalars per vertex");
        }
        if (texcoords_ == texcoords) {
            return;
        }
        texcoords_ = std::move(texcoords);
        bumpRevision();
    }

    /**
     * @brief Adopts a published colour buffer instead of copying its scalars.
     *
     * @param colors Packed linear RGBA colours, four scalars per vertex; an empty buffer clears the channel.
     * @throws std::invalid_argument when @p colors is null or its scalar count is not a multiple of four.
     */
    void setColorsBuffer(sptr<const Buffer<float>> colors)
    {
        if (colors == nullptr || colors->size() % kVec4Components != 0u) {
            throw std::invalid_argument("Mesh::setColorsBuffer: colors must hold four scalars per vertex");
        }
        if (colors_ == colors) {
            return;
        }
        colors_ = std::move(colors);
        bumpRevision();
    }

    /**
     * @brief Returns the number of vertices.
     *
     * @return Vertex count.
     */
    std::size_t vertexCount() const
    {
        return positions_->size() / kVec3Components;
    }

    /**
     * @brief Returns how many triangles this mesh's faces make.
     *
     * @details
     * - A triangle is the unit every ray query intersects and every renderer draws, so it is also the identity the
     *   triangle tree stores: the ordinal counted here is the primitive id a tree query reports.
     * - Each concrete mesh answers from its own topology - one triangle per face for a triangle mesh, two per face
     *   split along the first-to-third diagonal for a quad mesh, a fan per face for a mixed mesh - and the rule is the
     *   same one toTriangleMesh() uses, so a triangle keeps its ordinal across the conversion.
     * - A base mesh states no faces, so it answers zero.
     *
     * @return Triangle count; zero for a mesh that states no face topology.
     */
    virtual std::size_t triangleCount() const
    {
        return 0u;
    }

    /**
     * @brief Returns the three vertex indices of the triangle at @p triangle.
     *
     * @details
     * - The indices address positions(), so a triangle's corners are `positions()[(*corners)[0..2]]`; the tree build
     *   and a ray test both read a triangle this way, without materialising a triangle array.
     * - Indexed meshes go through the index buffer, others count vertices directly; either way the ordinal ordering
     *   matches triangleCount().
     *
     * @param triangle Triangle ordinal, below triangleCount().
     * @return The three vertex indices, or std::nullopt when the triangle does not exist or a corner is out of range.
     */
    virtual std::optional<std::array<std::uint32_t, 3>> triangleAt(std::size_t triangle) const
    {
        (void)triangle;
        return std::nullopt;
    }

    /**
     * @brief Returns how many independent line segments this mesh's topology makes.
     *
     * @details
     * - A line segment is the unit a line draw assembles and a line pick reports: two consecutive corners form one
     *   segment. A base mesh states no line topology, so it answers zero; `LineMesh` overrides it.
     * - The ordinal counted here is the same one `segmentAt()` and an indexed line primitive's segment ordinal use,
     *   so a hit maps back to one mesh segment without a second numbering rule.
     *
     * @return Segment count; zero for a mesh that states no line topology.
     */
    virtual std::size_t segmentCount() const
    {
        return 0u;
    }

    /**
     * @brief Returns the two vertex indices of the line segment at @p segment.
     *
     * @details
     * - The indices address `positions()`, like `triangleAt()`: callers read `positions()[(*corners)[0..1]]` and never
     *   need the mesh's indexing rule. An indexed line mesh reads its index buffer; a sequential one counts vertices
     *   directly. The ordinal ordering matches `segmentCount()`.
     *
     * @param segment Segment ordinal, below `segmentCount()`.
     * @return The two vertex indices, or std::nullopt when the segment does not exist or a corner is out of range.
     */
    virtual std::optional<std::array<std::uint32_t, 2>> segmentAt(std::size_t segment) const
    {
        (void)segment;
        return std::nullopt;
    }

    /**
     * @brief Returns the cached axis-aligned bounding box.
     *
     * @details
     * - The cache is EMPTY until setAabb() or computeAabb() fills it, and is cleared by setPositions(), so a non-empty
     *   box always describes the stored vertices.
     *
     * @return Cached box, empty until set or computed.
     */
    const Aabb& aabb() const
    {
        return aabb_;
    }

    /**
     * @brief Stores an axis-aligned bounding box in the cache.
     *
     * @details
     * - A cache write, not content: it does not move revision().
     *
     * @param aabb Box to cache.
     */
    void setAabb(const Aabb& aabb)
    {
        aabb_ = aabb;
    }

    /**
     * @brief Computes and caches the axis-aligned box of all positions.
     *
     * @details
     * - A cache write, not content: it does not move revision().
     *
     * @return Computed box; an empty position set yields the zero box.
     */
    Aabb computeAabb()
    {
        aabb_ = Aabb::compute(positions());
        return aabb_;
    }

    /**
     * @brief Returns the cached triangle tree.
     *
     * @details
     * - The cache is UNBUILT until setBvh() or buildBvh() fills it, and an unbuilt tree answers every query with no
     *   candidate - it never falls back to a linear scan, because a silent full scan hides the missing build. A caller
     *   that needs hits checks hasBvh() first.
     * - It is dropped by everything that changes the triangles (setPositions(), setIndices(), and the face-offset setter
     *   of a mesh that stores one) and by nothing else: normals, texture coordinates and colours do not move a corner.
     * - The tree is `double` while the positions are `float`: every consumer queries with a `Rayd`, and narrowing that
     *   ray to float for a box test loses the far-from-origin precision a small leaf box needs. Widening the stored
     *   floats into the tree's boxes is exact, so the tree states the triangles' bounds without rounding them.
     *
     * @return Cached tree; an empty one when nothing was built or stored (see hasBvh()).
     */
    const Bvh& bvh() const
    {
        static const Bvh kUnbuilt{};
        return bvh_ != nullptr ? *bvh_ : kUnbuilt;
    }

    /**
     * @brief Returns the cached tree as the immutable object it is shared as.
     *
     * @details
     * - A built tree is never modified again: a rebuild publishes a NEW object and leaves the old one to whoever still
     *   holds it. That is what makes it safe for another frame to hold the same tree - the draw side adopts this handle
     *   instead of building a second tree over the same triangles.
     * - Sharing the handle costs one reference count; it does not copy a node.
     *
     * @return The tree, or null when nothing was built or stored.
     */
    std::shared_ptr<const Bvh> sharedBvh() const
    {
        return bvh_;
    }

    /**
     * @brief Reports whether the cached tree has been built.
     *
     * @return true when bvh() answers queries for the stored triangles.
     */
    bool hasBvh() const
    {
        return bvh_ != nullptr && bvh_->isBuilt();
    }

    /**
     * @brief Stores a triangle tree in the cache (a cache write, not content: revision() does not move).
     *
     * @details
     * - This is how a caller that configures its own builder keeps that choice: build it elsewhere and adopt it.
     * - The mesh has to be valid, and the tree has to be built and cover THIS mesh's triangles (one primitive per
     *   triangle, ids in triangle order), which is the same admission rule a draw applies to an adopted tree: a tree
     *   over another triangle set would report hits on triangles this mesh does not have, so it is rejected before
     *   it can enter the cache.
     *
     * @param tree Tree to cache; taken by value, moved into the published object.
     * @throws std::invalid_argument when this mesh is invalid, or @p tree is not built or covers a different
     *         triangle count; the cache is unchanged.
     */
    void setBvh(Bvh tree)
    {
        if (!isValid() || !tree.isBuilt() || tree.primCount() != triangleCount()) {
            throw std::invalid_argument("Mesh::setBvh: an invalid mesh or a tree that does not cover its triangles");
        }
        bvh_ = std::make_shared<const Bvh>(std::move(tree));
    }

    /**
     * @brief Builds the triangle tree from the stored triangles and caches it.
     *
     * @details
     * - One primitive per triangle, in triangle order, so `prim id == triangleCount()`'s ordinal: a hit turns into a
     *   triangle without a second lookup, and a face is one division away for the fixed-corner meshes.
     * - The registration, the numbering and the box rule are `vn::geom::spatial::buildTriangleBvh()`'s: the same call a
     *   draw's `Geometry::prepareBvh()` makes over its own stream, so the mesh frame and the draw frame cannot build
     *   differently numbered trees.
     * - All or nothing: an invalid mesh, a triangle whose corners are out of range, or a corner that is not finite leaves
     *   the cache empty and reports false rather than caching a tree that describes something else.
     * - The tree is built as a local object and published only when it is complete, so a reader never sees a tree that
     *   is halfway into the arena. A rebuild allocates; it cannot write into a tree someone else is still reading.
     *
     * @param builder Builder configuration; the default is the library's own choice.
     * @return true when the cache holds a built tree afterwards.
     */
    [[nodiscard]]
    bool buildBvh(const vn::geom::spatial::BvhBuilder& builder = {})
    {
        bvh_.reset();
        if (!isValid()) {
            return false; // a mesh whose channels disagree has no triangles to index
        }
        auto tree = std::make_shared<Bvh>();
        if (!vn::geom::spatial::buildTriangleBvh(*tree, *this, builder)) {
            return false;
        }
        bvh_ = std::move(tree);
        return true;
    }

    /**
     * @brief Restores the cache from a stored tree shape instead of re-running a split.
     *
     * @details
     * - The SHAPE is the part a build cannot recompute cheaply: which triangles share a leaf and in what order. A stored
     *   tree therefore comes back in one linear pass - the leaf boxes are recomputed from the CURRENT positions and every
     *   internal box is merged from its children (see `RestoreTopology`). A stale or foreign-but-well-formed shape can
     *   only produce a worse tree, never a wrong answer, which is why this needs no content fingerprint.
     * - It is `vn::geom::spatial::restoreTriangleBvh()` that does the work: the primitives are registered exactly as
     *   buildBvh() registers them, then the shape is installed and the result validated.
     * - All or nothing: an invalid mesh, or a shape that does not describe this mesh (a leaf outside the primitive order,
     *   an order that is not a permutation, an unreachable node, a height that is not the tree's own), leaves the cache
     *   empty and reports false. A caller treats that as "no cache", not as damage.
     *
     * @param shape The stored shape: nodes, primitive order and height, all from one tree (see Bvh::topology()).
     * @return true when the cache holds a built tree afterwards.
     */
    [[nodiscard]]
    bool restoreBvh(vn::geom::spatial::BvhTopologyView shape)
    {
        bvh_.reset();
        if (!isValid()) {
            return false; // a mesh whose channels disagree has no triangles to index
        }
        auto tree = std::make_shared<Bvh>();
        if (!vn::geom::spatial::restoreTriangleBvh(*tree, *this, shape)) {
            return false;
        }
        bvh_ = std::move(tree);
        return true;
    }

    /**
     * @brief Restores the cache from a stored tree shape it MAY CONSUME.
     *
     * @details
     * - The same contract as the view overload, with the shape handed over: a caller that just DECODED one owns it, and
     *   there is no reason to copy its arrays through a build job. The tree adopts them and re-derives every box from
     *   the current positions.
     * - A stale or foreign-but-well-formed shape can only produce a worse tree, never a wrong answer - that is why this
     *   needs no content fingerprint (see the view overload).
     * - All or nothing: an invalid mesh, or a shape that does not describe this mesh, leaves the cache empty and reports
     *   false.
     *
     * @param shape The stored shape, nodes, primitive order and height all from one tree; consumed when it is adopted.
     * @return true when the cache holds a built tree afterwards.
     */
    [[nodiscard]]
    bool restoreBvh(vn::geom::spatial::BvhTopology shape)
    {
        bvh_.reset();
        if (!isValid()) {
            return false; // a mesh whose channels disagree has no triangles to index
        }
        auto tree = std::make_shared<Bvh>();
        if (!vn::geom::spatial::restoreTriangleBvh(*tree, *this, std::move(shape))) {
            return false;
        }
        bvh_ = std::move(tree);
        return true;
    }

    /**
     * @brief Drops the cached tree.
     *
     * @details
     * - A mesh type that stores its own face topology calls this when that topology changes, the way setIndices() does
     *   for the corner stream every mesh shares.
     * - A caller still holding the previous sharedBvh() keeps a valid tree: dropping the cache does not touch the object,
     *   it stops publishing it.
     */
    void clearBvh()
    {
        bvh_.reset();
    }

  protected:
    /**
     * @brief Reports whether @p buffer holds exactly the scalars in @p values.
     *
     * @details
     * - The no-op test channel setters share: equal size and byte-identical elements, so re-stating the stored array
     *   keeps the buffer identity and its derived caches. The comparison is over the stored representation (float and
     *   index scalars carry no padding), not a numeric tolerance.
     *
     * @param buffer Buffer to compare, or null for an empty buffer.
     * @param values Scalars a setter was handed.
     * @return true when both hold the same count and the same bytes.
     */
    template <typename T>
    static bool sameValues(const sptr<const Buffer<T>>& buffer, std::span<const T> values) noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>, "sameValues compares stored bytes, so T must be trivially copyable");
        if (buffer == nullptr) {
            return values.empty();
        }
        const std::span<const T> current = buffer->view();
        return current.size() == values.size() &&
               (current.empty() || std::memcmp(current.data(), values.data(), current.size() * sizeof(T)) == 0);
    }

    /**
     * @brief Creates a buffer by adopting its vector storage.
     *
     * @details
     * - The handle comes back MUTABLE because this is the call that creates the bytes; the channel member it is stored
     *   into is const, so publishing it gives up the right to write through it.
     *
     * @param values Values to move into the buffer.
     * @return New buffer owning the values.
     */
    template <typename U>
    [[nodiscard]]
    static sptr<Buffer<U>> makeBuffer(std::vector<U> values)
    {
        return vn::make_shared<Buffer<U>>(std::move(values));
    }

  protected:
    sptr<const Buffer<float>> positions_; ///< Packed positions; three scalars per vertex. Replaced, never written through.
    sptr<const Buffer<float>> normals_; ///< Optional packed normals; three scalars per vertex.
    sptr<const Buffer<float>> texcoords_; ///< Optional packed texture coordinates; two scalars per vertex.
    sptr<const Buffer<float>> colors_; ///< Optional packed linear RGBA colours; four scalars per vertex.
    sptr<const Buffer<std::uint32_t>> indices_; ///< Optional face-corner indices; empty selects sequential vertices.

  private:
    static std::span<const Vec3> asVec3(std::span<const float> scalars)
    {
        static_assert(sizeof(Vec3) == kVec3Components * sizeof(float));
        static_assert(alignof(Vec3) == alignof(float));
        return { reinterpret_cast<const Vec3*>(scalars.data()), scalars.size() / kVec3Components };
    }

    static std::span<const Vec2> asVec2(std::span<const float> scalars)
    {
        static_assert(sizeof(Vec2) == kVec2Components * sizeof(float));
        static_assert(alignof(Vec2) == alignof(float));
        return { reinterpret_cast<const Vec2*>(scalars.data()), scalars.size() / kVec2Components };
    }

    static std::span<const Vec4> asVec4(std::span<const float> scalars)
    {
        static_assert(sizeof(Vec4) == kVec4Components * sizeof(float));
        static_assert(alignof(Vec4) == alignof(float));
        return { reinterpret_cast<const Vec4*>(scalars.data()), scalars.size() / kVec4Components };
    }

    static std::vector<float> packVec3(Vec3fArray values)
    {
        return packScalars<kVec3Components>(std::move(values));
    }

    static std::vector<float> packVec2(Vec2fArray values)
    {
        return packScalars<kVec2Components>(std::move(values));
    }

    static std::vector<float> packVec4(Vec4fArray values)
    {
        return packScalars<kVec4Components>(std::move(values));
    }

    /**
     * @brief Packs vertex elements into their scalar run by copying the elements' bytes.
     *
     * @tparam Components Scalars per element; asserted to match the element's size.
     * @tparam V          Element type; must be trivially copyable.
     *
     * @param values Elements to pack.
     * @return The packed scalars, Components per element.
     */
    template <std::size_t Components, typename V>
    static std::vector<float> packScalars(std::vector<V> values)
    {
        static_assert(std::is_trivially_copyable_v<V>, "packScalars copies the elements' bytes, so V must be trivially copyable");
        static_assert(sizeof(V) == Components * sizeof(float), "a vertex element must pack into exactly Components scalars");

        std::vector<float> scalars(values.size() * Components);
        if (!scalars.empty()) {
            std::memcpy(scalars.data(), values.data(), scalars.size() * sizeof(float));
        }
        return scalars;
    }

    Aabb aabb_{ Aabb::empty() };
    std::shared_ptr<const Bvh> bvh_{}; ///< Derived cache, published immutable: the tree, null until built, set or restored.
};

static_assert(vn::geom::spatial::TriangleSource<Mesh>,
              "a mesh owes exactly the three facts a triangle tree is built from (positions, triangle count, corners), so "
              "the mesh frame and the draw frame build their trees through the same contract");

VN_MODELS_NS_END
