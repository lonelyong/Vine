#include <vine/graphics/Geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

#include <vine/geom/spatial/BvhBuilder.hpp>
#include <vine/geom/spatial/SolidTessellation.hpp>
#include <vine/models/LineMesh.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Primitive.hpp>
#include <vine/models/PrimitiveDispatch.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/SolidTessellation.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/ShaderAbi.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/math/Point3.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>

#include "DerivedStreamCache.hpp"
#include "TriangleStream.hpp"

VN_GRAPHICS_NS_BEGIN

using vn::math::Vec3d;

VN_OBJECT_META_IMPL(Geometry, Node);

GeometryDescription::GeometryDescription(ContentRef ref, std::vector<GeometryChannel> channels, std::vector<Primitive> primitives)
  : ref_(ref)
  , channels_(std::move(channels))
  , primitives_(std::move(primitives))
{}

GeometryDescription::~GeometryDescription() = default;

std::uint64_t GeometryDescription::revision() const noexcept
{
    return ref_.revision;
}

ContentRef GeometryDescription::ref() const noexcept
{
    return ref_;
}

std::span<const GeometryChannel> GeometryDescription::channels() const noexcept
{
    return channels_;
}

std::span<const Primitive> GeometryDescription::primitives() const noexcept
{
    return primitives_;
}

Geometry::Geometry() = default;

Geometry::~Geometry() = default;

namespace
{

/// Scalars per vertex of an attribute channel — the mesh's own element layout, which sharing reads directly.
constexpr std::uint32_t kVec3Components = vn::models::Mesh::kVec3Components;
constexpr std::uint32_t kVec2Components = vn::models::Mesh::kVec2Components;
constexpr std::uint32_t kVec4Components = vn::models::Mesh::kVec4Components;

/**
 * @brief Converts a triangle mesh into a geometry, sharing its attribute buffers.
 *
 * @param mesh Triangle mesh to convert; a mesh that is not valid yields no geometry.
 * @return New geometry holding the mesh's streams, or null when nothing is drawable.
 */
sptr<Geometry> geometryFromMesh(const vn::models::TriangleMesh& mesh)
{
    if (!mesh.isValid()) {
        return {};
    }

    // The mesh already holds float in the upload layout, so every channel is SHARED with the mesh, not copied.
    auto       geometry  = vn::make_shared<Geometry>();
    const auto positions = mesh.positions();
    geometry->setPositions(mesh.positionsBuffer());

    if (mesh.normals().size() == positions.size()) {
        geometry->setNormals(mesh.normalsBuffer());
    }
    if (mesh.texcoords().size() == positions.size()) {
        geometry->setTexcoords2(mesh.texcoordsBuffer());
    }
    if (!mesh.colors().empty() && mesh.colors().size() == positions.size()) {
        geometry->setColors(mesh.colorsBuffer());
    }

    Primitive primitive;
    primitive.topology = Topology::Triangles;
    if (mesh.hasIndices()) {
        primitive.indices = Primitive::IndexSpan::whole(mesh.indicesBuffer());
    }
    geometry->setPrimitive(0U, std::move(primitive));
    // ADOPTION happens here and only here (2.5): this draw IS the mesh's triangle stream - the same position buffer,
    // the whole index buffer, triangle list, one primitive per triangle - so the geometry holds the mesh's tree
    // instead of building a second one over the same triangles. A mesh without a built tree simply adopts nothing.
    // A triangulated Quad/Mixed mesh adopts nothing either: its stream comes from a NEW buffer, and "the values happen
    // to be equal" is not the identity this cache keys on.
    (void)geometry->adoptBvh(0u, mesh.sharedBvh());
    return geometry;
}

/**
 * @brief Converts a line/segment mesh into a geometry, sharing its attribute buffers.
 *
 * @param mesh Line mesh to convert; an invalid mesh yields no geometry.
 * @return New geometry holding the mesh's channels with a line-list primitive, or null when nothing is drawable.
 */
sptr<Geometry> geometryFromLineMesh(const vn::models::LineMesh& mesh)
{
    if (!mesh.isValid()) {
        return {};
    }

    auto       geometry  = vn::make_shared<Geometry>();
    const auto positions = mesh.positions();
    geometry->setPositions(mesh.positionsBuffer());

    if (mesh.normals().size() == positions.size()) {
        geometry->setNormals(mesh.normalsBuffer());
    }
    if (mesh.texcoords().size() == positions.size()) {
        geometry->setTexcoords2(mesh.texcoordsBuffer());
    }
    if (!mesh.colors().empty() && mesh.colors().size() == positions.size()) {
        geometry->setColors(mesh.colorsBuffer());
    }

    Primitive primitive;
    primitive.topology = Topology::Lines;
    if (mesh.hasIndices()) {
        primitive.indices = Primitive::IndexSpan::whole(mesh.indicesBuffer());
    }
    geometry->setPrimitive(0U, std::move(primitive));
    return geometry;
}

/**
 * @brief Converts a mesh, triangulating the polygon kinds at this boundary.
 *
 * @param mesh Mesh to convert.
 * @return New geometry, or null when the mesh holds nothing drawable.
 */
sptr<Geometry> geometryFromShapeMesh(const vn::models::Mesh& mesh)
{
    if (const auto* triangle_mesh = obj_cast<vn::models::TriangleMesh>(&mesh)) {
        return geometryFromMesh(*triangle_mesh);
    }
    // A polygon mesh is triangulated HERE, at the one boundary that hands data to the renderer, so every geometry a
    // draw can see is a triangle mesh; an invalid mesh yields no geometry instead of throwing from the converter.
    if (const auto* quad_mesh = obj_cast<vn::models::QuadMesh>(&mesh)) {
        return quad_mesh->isValid() ? geometryFromMesh(*quad_mesh->toTriangleMesh()) : sptr<Geometry>();
    }
    if (const auto* mixed_mesh = obj_cast<vn::models::MixedMesh>(&mesh)) {
        return mixed_mesh->isValid() ? geometryFromMesh(*mixed_mesh->toTriangleMesh()) : sptr<Geometry>();
    }
    if (const auto* line_mesh = obj_cast<vn::models::LineMesh>(&mesh)) {
        return geometryFromLineMesh(*line_mesh);
    }
    return {};
}

/**
 * @brief Whether two attribute channels name the same slice of the same buffer.
 */
bool sameChannel(const AttributeChannel& left, const AttributeChannel& right) noexcept
{
    return left.values.get() == right.values.get() && left.components == right.components && left.offset == right.offset &&
           left.scalarCount == right.scalarCount;
}

} // namespace

void Geometry::addBuffer(std::uint32_t location, const AttributeChannel& buffer)
{
    bool       changed  = false;
    const auto existing = attributes_.find(location);
    if (existing == attributes_.end() || !sameChannel(existing->second, buffer)) {
        attributes_[location] = buffer;
        changed               = true;
    }
    // DATA IMPLIES A DRAW, and this is the ONE door every channel comes through (setPositions and the other
    // convenience setters are addBuffer with a stated location): positions are the one required channel, so
    // installing them states the default draw (triangles, non-indexed) - which is what a single-part geometry
    // means, and what makes "I set data and nothing was drawn" impossible. A caller that wants another
    // topology or several parts edits/appends its primitives.
    if (location == attributeLocation(VertexAttribute::Position) && primitives_.empty()) {
        primitives_.emplace_back();
        // The tree slots follow the primitive list one for one (see prepareBvh): a draw added anywhere is a stream
        // that may cache a tree.
        triangle_trees_.emplace_back();
        changed = true;
    }
    if (changed) {
        bumpRevision(); // the shape description changed: one announcement, and the content change with it
    }
}

void Geometry::removeBuffer(std::uint32_t location)
{
    if (attributes_.erase(location) != 0U) {
        bumpRevision();
    }
}

bool Geometry::hasBuffer(std::uint32_t location) const
{
    return attributes_.find(location) != attributes_.end();
}

const AttributeChannel* Geometry::buffer(std::uint32_t location) const
{
    const auto it = attributes_.find(location);
    return it != attributes_.end() ? &it->second : nullptr;
}

std::size_t Geometry::bufferCount() const
{
    return attributes_.size();
}

std::vector<std::uint32_t> Geometry::bufferLocations() const
{
    std::vector<std::uint32_t> locations;
    locations.reserve(attributes_.size());
    for (const auto& entry : attributes_) {
        locations.push_back(entry.first);
    }
    return locations;
}

void Geometry::setPositions(sptr<const vn::Buffer<float>> positions, std::size_t first_vertex, std::size_t vertex_count)
{
    // The location is the shader ABI's (ShaderAbi.hpp), never a number written here: the built-in
    // shaders declare the attribute where attributeLocation() says, so the two move together.
    // ONE door: a whole buffer is the segment form with the whole range stated (slice() takes VERTICES),
    // so "which part of an arena" cannot come to mean one thing here and another there.
    addBuffer(attributeLocation(VertexAttribute::Position), AttributeChannel::slice(std::move(positions), kVec3Components, first_vertex, vertex_count));
}

bool Geometry::hasPositions() const
{
    return hasBuffer(attributeLocation(VertexAttribute::Position));
}

std::size_t Geometry::positionCount() const
{
    const AttributeChannel* positions = buffer(attributeLocation(VertexAttribute::Position));
    return positions != nullptr ? positions->vertexCount() : 0u;
}

void Geometry::setNormals(sptr<const vn::Buffer<float>> normals, std::size_t first_vertex, std::size_t vertex_count)
{
    addBuffer(attributeLocation(VertexAttribute::Normal), AttributeChannel::slice(std::move(normals), kVec3Components, first_vertex, vertex_count));
}

bool Geometry::hasNormals() const
{
    return hasBuffer(attributeLocation(VertexAttribute::Normal));
}

std::size_t Geometry::normalCount() const
{
    const AttributeChannel* normals = buffer(attributeLocation(VertexAttribute::Normal));
    return normals != nullptr ? normals->vertexCount() : 0u;
}

void Geometry::setTexcoords2(sptr<const vn::Buffer<float>> texcoords, std::size_t first_vertex, std::size_t vertex_count)
{
    // Two scalars per vertex here, and a caller states VERTICES: a segment of three vertices is six scalars.
    addBuffer(kTexCoordLocation, AttributeChannel::slice(std::move(texcoords), kVec2Components, first_vertex, vertex_count));
}

bool Geometry::hasTexcoords() const
{
    return hasBuffer(kTexCoordLocation);
}

std::size_t Geometry::texcoordCount() const
{
    const AttributeChannel* texcoords = buffer(kTexCoordLocation);
    return texcoords != nullptr ? texcoords->vertexCount() : 0u;
}

std::uint32_t Geometry::texcoordComponents() const
{
    // The width of the slot, straight off the channel: 2 (setTexcoords2), 3 (setTexcoords3) or 0 when the
    // slot is empty. It is what a consumer reads to know which sampler the data is shaped for.
    const AttributeChannel* texcoords = buffer(kTexCoordLocation);
    return texcoords != nullptr ? texcoords->components : 0u;
}

void Geometry::setTexcoords3(sptr<const vn::Buffer<float>> texcoords, std::size_t first_vertex, std::size_t vertex_count)
{
    // The SAME slot as setTexcoords2, with the other width: three scalars per vertex, which is what a cube
    // map is sampled by direction with. What the width MEANS stays the sampler's business (a user program
    // may read these three as a volume coordinate); the engine's own program reads it as a direction.
    addBuffer(kTexCoordLocation, AttributeChannel::slice(std::move(texcoords), kVec3Components, first_vertex, vertex_count));
}

void Geometry::setColors(sptr<const vn::Buffer<float>> colors, std::size_t first_vertex, std::size_t vertex_count)
{
    // Four scalars per vertex, the width the canonical colour attribute is DECLARED with (a `vec4` in the
    // engine's stages): a caller states VERTICES and the stride is the ABI's, as with every other role.
    addBuffer(kColorLocation, AttributeChannel::slice(std::move(colors), kVec4Components, first_vertex, vertex_count));
}

bool Geometry::hasColors() const
{
    return hasBuffer(kColorLocation);
}

std::size_t Geometry::colorCount() const
{
    const AttributeChannel* colors = buffer(kColorLocation);
    return colors != nullptr ? colors->vertexCount() : 0u;
}

namespace
{

/**
 * @brief Whether two primitives describe the same draw (an assignment that changes nothing).
 */
bool samePrimitive(const Primitive& a, const Primitive& b) noexcept
{
    return a.topology == b.topology && a.indices.values.get() == b.indices.values.get() && a.indices.first == b.indices.first &&
           a.indices.count == b.indices.count && a.material == b.material && a.program.get() == b.program.get() &&
           a.instance_transforms.values.get() == b.instance_transforms.values.get() && a.instance_transforms.first == b.instance_transforms.first &&
           a.instance_transforms.count == b.instance_transforms.count && a.instance_count == b.instance_count;
}

} // namespace

void Geometry::addPrimitive(Primitive primitive)
{
    primitives_.push_back(std::move(primitive));
    // The tree slots follow the primitive list one for one (see prepareBvh).
    triangle_trees_.emplace_back();
    // A new draw is a shape change (and maybe a different extent): bumpRevision() announces the description and the
    // content change together, so the frame memo cannot answer from the list it built before this call.
    bumpRevision();
}

void Geometry::setPrimitive(std::size_t index, Primitive primitive)
{
    if (index >= primitives_.size()) {
        ++ignored_primitive_edits_;
        return;
    }
    if (samePrimitive(primitives_[index], primitive)) {
        return; // an assignment that changes nothing must not cost the frame's collection
    }
    primitives_[index] = std::move(primitive);
    bumpRevision();
}

void Geometry::clearPrimitives()
{
    if (primitives_.empty()) {
        return;
    }
    primitives_.clear();
    triangle_trees_.clear();
    bumpRevision();
}

const Primitive* Geometry::primitive(std::size_t index) const
{
    return index < primitives_.size() ? &primitives_[index] : nullptr;
}

std::size_t Geometry::primitiveCount() const
{
    return primitives_.size();
}

std::size_t Geometry::triangleCount(std::size_t draw) const
{
    const Primitive*        primitive = this->primitive(draw);
    const AttributeChannel* positions = buffer(attributeLocation(VertexAttribute::Position));
    if (primitive == nullptr || positions == nullptr || positions->values == nullptr || positions->components < 3u) {
        return 0u;
    }
    const std::size_t corners = primitive->isIndexed() ? primitive->indexCount() : positions->vertexCount();
    return triangleCountOf(corners, primitive->topology);
}

std::span<const Primitive> Geometry::primitives() const
{
    return primitives_;
}

std::uint64_t Geometry::ignoredPrimitiveEdits() const noexcept
{
    return ignored_primitive_edits_;
}

bool Geometry::setInstanceTransforms(std::size_t index, BufferSlice<float> transforms)
{
    if (index >= primitives_.size()) {
        ++ignored_primitive_edits_;
        return false;
    }
    Primitive updated = primitives_[index];
    if (!updated.setInstanceTransforms(std::move(transforms))) {
        return false;
    }
    if (samePrimitive(primitives_[index], updated)) {
        // The slice is the same, so the shape description did not move; an accepted call still re-announces the
        // content epoch because the bytes behind that slice may have changed. Bytes stay the buffer's own
        // announcement (Buffer::setRevision): this call does not move the shape revision.
        invalidateBounds();
        return true;
    }
    primitives_[index] = std::move(updated);
    bumpRevision();
    return true;
}

bool Geometry::setInstanceCount(std::size_t index, std::size_t count)
{
    return updatePrimitive(index, [count](Primitive& primitive) {
        primitive.setInstanceCount(count);
        return true;
    });
}

bool Geometry::clearInstanceCount(std::size_t index)
{
    return updatePrimitive(index, [](Primitive& primitive) {
        primitive.clearInstanceCount();
        return true;
    });
}

bool Geometry::clearInstanceTransforms(std::size_t index)
{
    return updatePrimitive(index, [](Primitive& primitive) {
        primitive.clearInstanceTransforms();
        return true;
    });
}

MaterialBinding Geometry::material() const
{
    return material_;
}

void Geometry::setMaterial(MaterialBinding material)
{
    if (material_ == material) {
        return; // an assignment that changes nothing must not cost the frame's collection
    }
    material_ = std::move(material);
    // The collector folds this default into the primitive's material; a memo built before the edit must
    // not answer with the old one.
    announceContentChange();
}

sptr<ShaderProgram> Geometry::program() const
{
    return program_;
}

void Geometry::setProgram(sptr<ShaderProgram> program)
{
    if (program_.get() == program.get()) {
        return;
    }
    program_ = std::move(program);
    announceContentChange();
}

std::uint64_t Geometry::revision() const
{
    return revision_;
}

sptr<const GeometryDescription> Geometry::description() const
{
    // ONE VALUE PER REVISION, BUILT ONCE (see detail::DescriptionCache): two engines may describe one geometry at the
    // same time and both get the same object, which is what lets a backend key its rows by the value's own identity
    // (`ref()`) and rebuild nothing on a steady frame. The cache key IS revision_ - every shape setter that changes
    // the authored value bumps it, so a description built here stays the current one until the next accepted edit.
    // SHAPE EDITS ARE STILL THE OWNING THREAD'S ACT: the cache makes readers safe, not a concurrent edit (C22).
    return description_.get(
        [this] { return revision_; },
        [this](const std::uint64_t revision) {
            std::vector<GeometryChannel> channels;
            channels.reserve(attributes_.size());
            for (const auto& [location, channel] : attributes_) {
                channels.push_back(GeometryChannel{ location, channel });
            }
            return vn::make_shared<GeometryDescription>(contentRefOf(id(), revision), std::move(channels), primitives_);
        });
}

sptr<const GeometryDescription> Geometry::cachedDescription() const noexcept
{
    // THE READ-ONLY FACE (see detail::DescriptionCache::peek): the release path names the entry this object already
    // left, which is the cached value - and it must never build the shape the object moved on to, nor replace what the
    // cache holds (a revision nobody described has nothing resident).
    return description_.peek([this] { return revision_; });
}

void Geometry::setRevision(std::uint64_t revision) noexcept
{
    revision_ = revision;
    // The announced revision keys the data box AND every cached box above this leaf: a host that edits
    // bytes through a buffer announces here (see Node::invalidateBounds).
    invalidateBounds();
}

void Geometry::bumpRevision() noexcept
{
    ++revision_;
    invalidateBounds();
}

std::size_t Geometry::vertexCount() const
{
    return positionCount();
}

namespace
{

/**
 * @brief Computes the local-space AABB of the location-0 position buffer.
 *
 * The buffer's declared components are its stride, so a vec4 position channel
 * contributes its xyz and skips the trailing w (mirroring the backend, which
 * unpacks locations the same way). A channel that cannot carry xyz (< 3
 * components) bounds nothing — previously the loop assumed three floats per
 * vertex, which mis-read vec4 data and produced a WRONG bound (and therefore
 * wrong frustum culling) for such geometry.
 *
 * @param geometry Geometry to bound.
 * @return Local-space AABB (empty when no usable positions are present).
 */
Aabbd scanLocalBounds(const Geometry* geometry)
{
    const AttributeChannel* positions = geometry->buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->empty() || positions->components < 3u) {
        return Aabbd::empty();
    }
    Aabbd             box   = Aabbd::empty();
    const std::size_t count = positions->vertexCount();
    for (std::size_t v = 0; v < count; ++v) {
        const std::array<float, 3> p = positions->xyz(v);
        box.expandBy(Vec3d(p[0], p[1], p[2]));
    }
    return box;
}

} // namespace

Aabbd Geometry::localBounds() const
{
    // The bound of the location-0 positions in the leaf's OWN frame: the"data-derived" half of
    // boundingBox(), and the half a collection walk can place itself (it already holds the accumulated
    // world matrix - see Scene.cpp).
    //
    // The LOCAL half is remembered between calls: the pass asks every geometry for its bound on every
    // frame it walks (a moving camera invalidates the frame memo), and scanning the vertices for a box
    // that nothing announced a change to was O(visible vertices) per frame — the whole cost of frustum
    // culling, paid before any culling decision could save anything. The keys are the stream the box was
    // computed from plus this geometry's revision, so a writer that announces an edit gets a fresh box
    // (the same "announce it and consumers may cache" contract every other cache here follows).
    const AttributeChannel* positions         = buffer(attributeLocation(VertexAttribute::Position));
    const void* const       buffer_ptr        = positions != nullptr ? positions->values.get() : nullptr;
    const std::uint64_t     buffer_revision   = positions != nullptr && positions->values != nullptr ? positions->values->revision() : 0u;
    const std::size_t       positions_offset  = positions != nullptr ? positions->offset : 0u;
    const std::size_t       positions_scalars = positions != nullptr ? positions->scalarCount : 0u;
    const std::uint32_t     positions_components = positions != nullptr ? positions->components : 0u;

    const bool cached = local_bounds_.valid && local_bounds_.buffer == buffer_ptr && local_bounds_.revision == buffer_revision &&
                        local_bounds_.offset == positions_offset && local_bounds_.scalars == positions_scalars &&
                        local_bounds_.components == positions_components && local_bounds_.geometry_revision == revision_;
    if (!cached) {
        local_bounds_.buffer            = buffer_ptr;
        local_bounds_.revision          = buffer_revision;
        local_bounds_.offset            = positions_offset;
        local_bounds_.scalars           = positions_scalars;
        local_bounds_.components        = positions_components;
        local_bounds_.geometry_revision = revision_;
        local_bounds_.box               = scanLocalBounds(this);
        local_bounds_.valid             = true;
        ++local_bounds_computations_;
    }
    return local_bounds_.box;
}

std::optional<Aabbd> Geometry::subtreeBounds() const
{
    // A SUBCLASS may place itself differently (the legacy contract let it answer through its own
    // boundingBox()): only the engine's exact leaf can hand out the data box in its own frame.
    if (typeid(*this) != typeid(Geometry)) {
        return std::nullopt;
    }
    // SCENE CONTEXT HOOK: during a scene traversal/bake/pick the scene-owned DerivedStreamCache is installed on this
    // thread, so the shared stream identity (not this leaf object) keys the bounds. Outside such a walk this is null
    // and the direct public call keeps its per-object localBounds() cache behavior.
    if (detail::DerivedStreamCache* cache = detail::activeDerivedStreamCache(); cache != nullptr) {
        return detail::derivedGeometrySubtreeBounds(*this, *cache);
    }
    const Aabbd data_box = localBounds();
    if (primitives_.empty()) {
        return data_box;
    }
    Aabbd box = Aabbd::empty();
    for (const Primitive& primitive : primitives_) {
        if (!primitive.hasInstances()) {
            box.expandBy(data_box); // this draw is one placement of the data
            continue;
        }
        const std::size_t instances = primitive.instanceCount();
        for (std::size_t instance = 0u; instance < instances; ++instance) {
            const std::optional<vn::math::Mat4d> matrix = primitive.instanceMatrix(instance);
            if (matrix.has_value()) {
                box.expandBy(data_box.transformed(*matrix));
            }
        }
    }
    return box;
}

Aabbd Geometry::boundingBox() const
{
    // The same LOCAL box a collection walk transforms with the matrix IT accumulated (see Scene.cpp's
    // bounds cache), placed by this leaf's own worldMatrix(): one spelling of "place the box"
    // (Aabb::transformed), so the walk's answer and this one cannot disagree (a test pins it).
    if (const std::optional<Aabbd> local = subtreeBounds(); local.has_value()) {
        return local->transformed(worldMatrix());
    }
    return localBounds().transformed(worldMatrix());
}

std::uint64_t Geometry::localBoundsComputationCount() const noexcept
{
    return local_bounds_computations_;
}

std::optional<Geometry::TriangleIndexKey> Geometry::triangleIndexKey(std::size_t draw) const
{
    const Primitive* primitive = this->primitive(draw);
    if (primitive == nullptr || !isTriangleTopology(primitive->topology)) {
        return std::nullopt;
    }
    const AttributeChannel* positions = buffer(attributeLocation(VertexAttribute::Position));
    if (positions == nullptr || positions->values == nullptr || positions->components < 3u) {
        return std::nullopt;
    }
    TriangleIndexKey key;
    key.positions          = positions->values.get();
    key.positions_revision = positions->values->revision();
    key.first_vertex       = positions->offset / positions->components;
    key.vertex_count       = positions->vertexCount();
    if (primitive->indices.values != nullptr) {
        key.indices          = primitive->indices.values.get();
        key.indices_revision = primitive->indices.values->revision();
        key.first_index      = primitive->indices.begin();
        key.index_count      = primitive->indices.size();
    }
    key.topology          = primitive->topology;
    key.geometry_revision = revision_;
    return key;
}

bool Geometry::prepareBvh(std::size_t draw, const vn::geom::spatial::BvhBuilder& builder)
{
    const std::optional<TriangleIndexKey> key = triangleIndexKey(draw);
    if (draw >= triangle_trees_.size() || !key.has_value()) {
        // Not a stream a tree can index: keep the answer "no tree" and drop anything a previous stream left behind.
        if (draw < triangle_trees_.size()) {
            triangle_trees_[draw] = TriangleTreeSlot{};
        }
        return false;
    }

    TriangleTreeSlot& slot = triangle_trees_[draw];
    if (slot.tree != nullptr && slot.key == *key) {
        return true; // already the tree of exactly these bytes
    }

    // The same key is the SAME stream: two draws over one index run share one immutable tree instead of building two
    // identical ones (C10). One reference count; no node is copied.
    for (std::size_t other = 0; other < triangle_trees_.size(); ++other) {
        if (other != draw && triangle_trees_[other].tree != nullptr && triangle_trees_[other].key == *key) {
            slot.key  = *key;
            slot.tree = triangle_trees_[other].tree;
            return true;
        }
    }

    DrawTriangleStream    view(*this, draw);
    const TriangleStream& stream = view.stream();
    if (!view.valid() || stream.triangleCount() == 0u) {
        slot = TriangleTreeSlot{};
        return false;
    }

    // Built into a local object and published only when complete: a reader never sees a half-built tree, and a
    // rebuild allocates a new one instead of writing into a tree someone else still holds (C1). The numbering and the
    // box rule are the geometry side's own (vn::geom::spatial::TriangleSource), so a draw's tree and a mesh's tree name
    // their triangles the same way and a mesh tree can be adopted below without a second conversion.
    auto tree = std::make_shared<Bvh>();
    if (!vn::geom::spatial::buildTriangleBvh(*tree, stream, builder)) {
        slot = TriangleTreeSlot{};
        return false; // a corner that names no stored vertex, or a position that is not finite: no tree, not a throw
    }
    // SEALED, because this tree is a CACHE of the draw's bytes and nothing can ever update it: its key is the stream
    // itself, so a stream that changes is answered with a NEW tree (see the branch above) rather than a refit. The
    // per-primitive volumes the build needed are therefore scratch, and dropping them is what keeps a 14-million-triangle
    // draw's tree from paying 48 bytes per triangle on top of its boxes.
    tree->seal();
    slot.key  = *key;
    slot.tree = std::move(tree);
    return true;
}

const Geometry::Bvh* Geometry::bvh(std::size_t draw) const
{
    if (draw >= triangle_trees_.size() || triangle_trees_[draw].tree == nullptr) {
        return nullptr;
    }
    const std::optional<TriangleIndexKey> key = triangleIndexKey(draw);
    if (!key.has_value() || !(triangle_trees_[draw].key == *key)) {
        return nullptr; // the stream moved: the cached tree describes bytes that are no longer drawn (C4)
    }
    return triangle_trees_[draw].tree.get();
}

bool Geometry::hasBvh(std::size_t draw) const
{
    return bvh(draw) != nullptr;
}

bool Geometry::adoptBvh(std::size_t draw, std::shared_ptr<const Bvh> tree)
{
    if (tree == nullptr || !tree->isBuilt() || draw >= triangle_trees_.size()) {
        return false;
    }
    const std::optional<TriangleIndexKey> key = triangleIndexKey(draw);
    if (!key.has_value()) {
        return false;
    }
    // One primitive per triangle, ids in triangle order, is what makes a primitive id equal the triangle ordinal.
    // The count is the cheap proof that the tree was built over this draw's stream and not another one.
    DrawTriangleStream view(*this, draw);
    if (!view.valid() || tree->primCount() != view.stream().triangleCount()) {
        return false;
    }
    triangle_trees_[draw].key  = *key;
    triangle_trees_[draw].tree = std::move(tree);
    return true;
}

void Geometry::clearBvh()
{
    for (TriangleTreeSlot& slot : triangle_trees_) {
        slot = TriangleTreeSlot{};
    }
}

std::uint64_t Geometry::triangleTestCount() const noexcept
{
    return triangle_tests_;
}

sptr<Buffer<float>> packAttribute(std::span<const vn::math::Vec3f> vertices)
{
    std::vector<float> scalars;
    scalars.reserve(vertices.size() * kVec3Components);
    for (const auto& v : vertices) {
        scalars.push_back(v.x);
        scalars.push_back(v.y);
        scalars.push_back(v.z);
    }
    return vn::make_shared<Buffer<float>>(std::move(scalars));
}

sptr<Buffer<float>> packAttribute(std::span<const vn::math::Vec2f> vertices)
{
    std::vector<float> scalars;
    scalars.reserve(vertices.size() * kVec2Components);
    for (const auto& v : vertices) {
        scalars.push_back(v.x);
        scalars.push_back(v.y);
    }
    return vn::make_shared<Buffer<float>>(std::move(scalars));
}

sptr<Buffer<std::uint32_t>> packIndices(std::span<const std::uint32_t> indices)
{
    return vn::make_shared<Buffer<std::uint32_t>>(std::vector<std::uint32_t>(indices.begin(), indices.end()));
}

sptr<Geometry> geometryFromShape(const vn::models::Shape& shape)
{
    // A shape that is not a mesh has no vertex data to hand the renderer: an analytic primitive becomes one here through
    // `tessellateSolid`, and the mesh helper triangulates the polygon kinds at this same boundary.
    if (const auto* mesh = obj_cast<vn::models::Mesh>(&shape)) {
        return geometryFromShapeMesh(*mesh);
    }
    if (const auto* primitive = obj_cast<vn::models::Primitive>(&shape)) {
        // The five analytic solids are a closed set: a primitive outside it draws nothing here, and the visitor is then
        // never called. The geometry side decides the triangles and the model side puts them into a mesh, which is what
        // the shared converter below understands; the arrays are moved, so nothing is copied twice.
        vn::geom::spatial::Triangulationf triangles;
        const bool is_solid = vn::models::visitPrimitive(*primitive, [&triangles](const auto& solid_shape) {
            triangles = vn::geom::spatial::tessellateSolid(solid_shape.solid());
        });
        if (!is_solid) {
            return sptr<Geometry>();
        }
        const auto mesh = vn::models::meshFromTriangulation(std::move(triangles));
        return mesh ? geometryFromShapeMesh(*mesh) : sptr<Geometry>();
    }
    return sptr<Geometry>();
}

VN_GRAPHICS_NS_END
