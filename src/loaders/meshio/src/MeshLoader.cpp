#include <vine/meshio/MeshLoader.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assimp/DefaultIOSystem.h>
#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/Importer.hpp>
#include <assimp/ProgressHandler.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <vine/models/ColorMaterial.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/models/PbrMaterial.hpp>
#include <vine/models/PhongMaterial.hpp>
#include <vine/math/Matrix4x4.hpp>
#include <vine/math/Transform3.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/progress/ProgressScope.hpp>

#include "UriCodec.hpp"

VN_MESHIO_NS_BEGIN

namespace
{

using Mesh         = vn::models::Mesh;
using TriangleMesh = vn::models::TriangleMesh;
using Material     = vn::models::Material;
using Model        = vn::models::Model;
using UInt32Array  = vn::models::UInt32Array;
using Vec2fArray    = vn::models::Vec2fArray;
using Vec3fArray    = vn::models::Vec3fArray;
using Vec4fArray    = vn::models::Vec4fArray;

/** @brief AABB diagonal, in source units, above which the source is read as millimetres rather than metres. */
constexpr float kMillimetreThreshold = 10.0f;

/**
 * @brief Share of a load's scale the byte read owns; the model build owns the rest.
 *
 * assimp reads and parses in ONE interleaved pass - the IO proxy sees the reads as the parser asks for them - so no
 * moment separates "the bytes are read" from "the parse starts" to be measured. The share is a stated split rather
 * than a measurement; it says the read is the larger half, which is what "read a file, then build a model" looks like
 * for every format this loader accepts.
 */
constexpr double kReadShare = 0.7;

/**
 * @brief Bytes one read reports before the next slice, so a parser that asks for the whole file in one call still
 *        moves the bar - and still sees a stop request between one slice and the next.
 */
constexpr std::size_t kReadReportChunk = 256U * 1024U;

/**
 * @brief Vertices (or faces) one conversion loop copies between two polls of the stop request.
 *
 * A channel of a huge mesh - a 38-million-triangle part has a hundred million positions - is the longest stretch of
 * work a build does, so it is polled between chunks: one predictable branch per 64 Ki items, and a stop lands inside
 * one channel instead of after the whole mesh.
 */
constexpr unsigned int kStopPollMask = 0xFFFFU;

// Both lists carry aiProcess_GenNormals, and it is worth knowing why. A file may describe no normals at all (an OBJ
// without `vn`), or ones that are worse than none: many STL writers store a zero facet normal and expect the reader to
// derive it - assimp's STL loader passes those through, and aiProcess_FindInvalidData (also in these lists, running
// BEFORE aiProcess_GenNormals) rejects a zero-length normal and drops the whole array. Either way the mesh would arrive
// without normals, and assimp fills them only for meshes that have none, so a file that does describe normals keeps them.
// The price is vertex splitting (a per-face normal cannot be shared by the faces around a vertex), and that price is
// stated rather than optimised away: every pass in these lists either completes a channel the file left out or drops a
// value that is not geometry, and none of them replaces a value that is present and valid.
//
// What the lists deliberately do NOT carry is the rest of the point. Each excluded pass is left commented out at the end
// of the list it was kept out of, so the omission sits where the list is read and not only in this comment:
// - aiProcess_JoinIdenticalVertices merges nothing on the kind of file this loader is built for. A CAD export gives
//   every face its own corners - per-face colours AND per-face normals - so coincident corners never compare equal and
//   the weld cannot merge them; the pass then keeps a hash entry per corner and buys nothing. On a 38-million-triangle
//   part (1.8 GB) that table was ~113 million entries alive at once and got the process killed by the OOM killer, while
//   the document it was optimising fits in a quarter of that. Every consumer reads a per-corner document the same way.
// - aiProcess_FixInfacingNormals REWRITES normals the file stated, on a guess: it decides a mesh faces inward and flips
//   its normals. Which way a normal faces is the file's fact to report, not the reader's to infer, so an inverted file
//   arrives inverted and a consumer that cares detects it, rather than having its data silently reversed.

/** @brief Post-processing every load runs, whichever entry it came in through. */
constexpr unsigned int kLoadFlags = aiProcess_Triangulate | aiProcess_FindInvalidData | aiProcess_GenNormals | aiProcess_ImproveCacheLocality |
                                    aiProcess_PreTransformVertices | aiProcess_OptimizeMeshes
    // | aiProcess_JoinIdenticalVertices - merges nothing on a per-face export; its table is the OOM (see above)
    // | aiProcess_FixInfacingNormals    - rewrites authored normals on a guess (see above)
    ;

/**
 * @brief Post-processing the model entry runs.
 *
 * What is missing is the point: aiProcess_PreTransformVertices would delete the node graph and bake every transform into
 * the vertices, and aiProcess_OptimizeMeshes would merge meshes and drop nodes - both would throw away the structure
 * this entry exists to keep. The two passes the load list excludes (see above) are excluded here as well, for the same
 * reasons: a weld cannot merge a per-face export, and a normal's facing is the file's fact.
 */
constexpr unsigned int kModelFlags = aiProcess_Triangulate | aiProcess_FindInvalidData | aiProcess_GenNormals | aiProcess_ImproveCacheLocality
    // | aiProcess_JoinIdenticalVertices - merges nothing on a per-face export; its table is the OOM (see above)
    // | aiProcess_FixInfacingNormals    - rewrites authored normals on a guess (see above)
    ;


/** @brief Bytes the stream entry moves per read while it drains a stream. */
constexpr std::size_t kDrainChunk = 64U * 1024U;

/**
 * @brief Reads a whole stream into memory, the way the stream entry has to.
 *
 * @param in         The stream to read; a failing stream ends the read.
 * @param out        Receives the bytes read so far, appended to what is already there.
 * @param read_stage The stage whose cancellation ends the drain between chunks, so a stopped read does not continue
 *                   to the end of a stream nobody is waiting for.
 * @return true when the stream was read to its end or the caller asked to stop, false when it broke.
 */
bool drainStream(std::istream& in, std::vector<unsigned char>& out, const vn::progress::ProgressScope& read_stage)
{
    std::array<char, kDrainChunk> chunk{};
    while (!read_stage.isCancelled()) {
        in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            out.insert(out.end(), chunk.data(), chunk.data() + static_cast<std::size_t>(got));
        }
        if (got < static_cast<std::streamsize>(chunk.size())) {
            break; // the end, or a source that broke - gcount() stops the loop either way
        }
    }
    return !in.bad();
}

/**
 * @brief The stop request one parse observes, shared by the two handlers assimp owns.
 *
 * assimp deletes the IO system and the progress handler it is given, so neither can own the answer; this is the object
 * both borrow, and it asks the caller's scope only until the answer changes. A stop seen once stays seen: an importer
 * that ignores a short read must not be able to talk the entry out of the cancellation it is about to report.
 */
class StopRequest {
  public:
    explicit StopRequest(vn::progress::ProgressScope& scope) noexcept
      : scope_(scope)
    {}

    /**
     * @brief Returns whether the caller asked to stop, latching the answer.
     *
     * @return true once the scope's cancellation has been seen.
     */
    bool requested()
    {
        if (!stopped_ && scope_.isCancelled()) {
            stopped_ = true;
        }
        return stopped_;
    }

    /**
     * @brief Returns whether a stop was already seen, without asking the scope again.
     *
     * @return true once requested() has answered true.
     */
    bool stopped() const noexcept
    {
        return stopped_;
    }

  private:
    vn::progress::ProgressScope& scope_;            // The caller's stage; its cancellation is the caller's token.
    bool                         stopped_{ false }; // Set once the stop was seen.
};

/**
 * @brief Wraps one assimp stream so every byte read advances the read stage of the caller's scale.
 *
 * The parser asks for its bytes through here whether it is reading the main file or a sibling one (.mtl,
 * .gltf.data), and the count is divided by the MAIN file's size - which is why the stage's local length is that size,
 * not the sum of every file: a source is expected to be read about once, and a sibling that pushes the count past it
 * is clamped by the stage rather than spending the build's share.
 */
class CountingIOStream final : public Assimp::IOStream {
  public:
    CountingIOStream(Assimp::IOStream* inner, vn::progress::ProgressScope& read_stage, StopRequest& stop) noexcept
      : inner_(inner)
      , read_stage_(read_stage)
      , stop_(stop)
    {}

    ~CountingIOStream() override
    {
        delete inner_;
    }

    CountingIOStream(const CountingIOStream&)            = delete;
    CountingIOStream& operator=(const CountingIOStream&) = delete;

    size_t Read(void* buffer, size_t size, size_t count) override
    {
        if (size == 0 || count == 0) {
            return inner_->Read(buffer, size, count);
        }
        // assimp's STL loader asks for the whole file in one Read; slicing the request keeps the report per byte even
        // when the caller's request is one lump. The return value stays "complete items read", as fread spells it.
        auto* const  out   = static_cast<unsigned char*>(buffer);
        const size_t bytes = size * count;
        size_t       total = 0;
        while (total < bytes) {
            // The one hook every file format runs through: a stop ends the read where it stands, and the parser then
            // sees a short source and fails. assimp's own progress hook cannot do this - only the importers that choose
            // to call it do, which is OBJ among the formats this loader accepts.
            if (stop_.requested()) {
                break;
            }
            const size_t slice = std::min(bytes - total, kReadReportChunk);
            const size_t got   = inner_->Read(out + total, 1, slice);
            if (got == 0) {
                break;
            }
            total += got;
            read_stage_.next(static_cast<double>(got));
            if (got < slice) {
                break; // short read: the source ended
            }
        }
        return total / size;
    }

    size_t Write(const void* buffer, size_t size, size_t count) override
    {
        return inner_->Write(buffer, size, count);
    }
    aiReturn Seek(size_t offset, aiOrigin origin) override
    {
        return inner_->Seek(offset, origin);
    }
    size_t Tell() const override
    {
        return inner_->Tell();
    }
    size_t FileSize() const override
    {
        return inner_->FileSize();
    }
    void Flush() override
    {
        inner_->Flush();
    }

  private:
    Assimp::IOStream*            inner_;      // The real stream; owned, deleted with this wrapper.
    vn::progress::ProgressScope& read_stage_; // The stage the byte count reports into.
    StopRequest&                 stop_;       // The stop request the read observes between slices.
};

/**
 * @brief The importer's default file system, with every stream it hands out wrapped to count its bytes.
 */
class CountingIOSystem final : public Assimp::DefaultIOSystem {
  public:
    CountingIOSystem(vn::progress::ProgressScope& read_stage, StopRequest& stop) noexcept
      : read_stage_(read_stage)
      , stop_(stop)
    {}

    Assimp::IOStream* Open(const char* file, const char* mode = "rb") override
    {
        if (stop_.requested()) {
            return nullptr; // a stop already seen must not open another file (an .mtl beside the model)
        }
        Assimp::IOStream* inner = DefaultIOSystem::Open(file, mode);
        if (inner == nullptr) {
            inner = openDecodedPath(file, mode);
        }
        if (inner == nullptr) {
            return nullptr;
        }
        return new CountingIOStream(inner, read_stage_, stop_);
    }

  private:
    /**
     * @brief Opens @p file through the default file system, falling back to a percent-decoded sibling path.
     *
     * @details
     * - A glTF sibling URI is percent-encoded; open the decoded UTF-8 path when the literal name is absent. Decoding
     *   the basename first keeps a literal `%` in the directory path intact; decoding the whole path covers a URI that
     *   also encodes a subdirectory component.
     *
     * @param file Literal path Assimp asked for.
     * @param mode Open mode Assimp passes through.
     * @return The opened stream, or null when neither candidate exists; the caller owns it.
     */
    Assimp::IOStream* openDecodedPath(const char* file, const char* mode)
    {
        const std::string_view path = file;
        const std::size_t      separator = path.find_last_of("/\\");
        const std::size_t      name_start = separator == std::string_view::npos ? 0u : separator + 1u;
        const std::string      name = std::string(path.substr(name_start));
        const std::string      decoded_name = detail::percentDecodeUriPath(name);
        if (decoded_name != name) {
            std::string candidate(path.substr(0u, name_start));
            candidate += decoded_name;
            if (Assimp::IOStream* stream = DefaultIOSystem::Open(candidate.c_str(), mode); stream != nullptr) {
                return stream;
            }
        }
        const std::string decoded = detail::percentDecodeUriPath(path);
        if (decoded != std::string(path)) {
            return DefaultIOSystem::Open(decoded.c_str(), mode);
        }
        return nullptr;
    }

    vn::progress::ProgressScope& read_stage_; // The stage every opened stream reports into.
    StopRequest&                 stop_;       // The stop request the whole file system observes.
};

/**
 * @brief Aborts assimp's parse when the caller asked it to stop.
 *
 * Only the importers that choose to call Update() reach this - OBJ reports its parse through it, STL and the other
 * formats this loader accepts never do - so this is the refinement and not the guarantee: the byte-counting IO proxy
 * checks the same request between read slices, which is what makes a stop land for every format. Here the granularity
 * is a parse step: the parser finishes one and then stops, rather than being torn out of the middle of it.
 */
class CancellationHandler final : public Assimp::ProgressHandler {
  public:
    explicit CancellationHandler(StopRequest& stop) noexcept
      : stop_(stop)
    {}

    bool Update(float /*percentage*/) override
    {
        return !stop_.requested();
    }

  private:
    StopRequest& stop_; // The stop request the parse observes between steps.
};

/**
 * @brief The vertex arrays one builder accumulates, and the facts a multi-mesh build has to remember.
 *
 * Every conversion from an assimp mesh to Vine vertex data goes through appendMeshAttributes(), so this is the ONE
 * shape "a mesh became vertex data" takes. The two flags are decisions a MERGE has to make and a single-mesh build
 * does not, which is why they belong to the target being filled rather than to the conversion:
 * - pad_missing_colors: a mesh that authors no colour carries OPAQUE WHITE, the multiplicative identity the shading
 *   applies - exactly what "no colour channel" means - so a merged entry looks like its parts drawn on their own.
 * - keep_texcoords: the merged entry answers "give me the triangles" and records none; a model entry keeps what the
 *   file held.
 */
struct MeshSink {
    Vec3fArray   positions; // Vertices appended so far, in scene order.
    Vec3fArray   normals;   // Per-vertex normals, in the same order as @ref positions.
    Vec4fArray   colors;    // Per-vertex colours (linear RGBA), in the same order as @ref positions.
    Vec2fArray   texcoords; // Per-vertex texture coordinates, when @ref keep_texcoords is on.
    UInt32Array indices;   // Triangle corners, rebased onto @ref positions.

    bool pad_missing_colors{ false };    // White for a mesh that authors none (see the note above).
    bool keep_texcoords{ false };        // Whether texture coordinates are recorded at all.
    bool any_mesh_has_colors{ false };   // True once an appended mesh AUTHORED a colour.
    bool every_mesh_has_normals{ true }; // False once an appended mesh carried none.
};

/**
 * @brief What both builders share: the scene and the options they were given, and the ONE translation from an assimp
 * mesh to Vine arrays.
 *
 * Private inheritance in both builders, deliberately: the base is a tool, not an interface, so nothing outside the two
 * builders can use it. The split the file follows is the one the two entries force - what BOTH need lives here
 * (protected), and what exists for one entry lives private in that entry's builder (materials and node building in
 * ModelBuilder, node walking in MergedMeshBuilder).
 */
class MeshBuilderBase {
  protected:
    /**
     * @brief Binds the builder to the scene it reads and the options it measures against.
     *
     * @param options  The load options; they outlive the builder.
     * @param scene    The parsed scene; it outlives the builder.
     * @param progress The build stage one step is reported into per mesh, or nullptr when unobserved.
     */
    MeshBuilderBase(const MeshLoader::Options& options, const aiScene& scene, vn::progress::ProgressScope* progress = nullptr) noexcept
      : options_(options)
      , scene_(scene)
      , progress_(progress)
    {}

    /**
     * @brief Reports one mesh as built, or reports that the caller asked to stop.
     *
     * The build stage's local length is the scene's mesh count, so each mesh advances it by one step; an unobserved
     * load has a null stage and this is a no-op.
     *
     * @return false when the caller's stop request was seen: the builder unwinds and build() answers nothing, so no
     *         half-built model can leave it.
     */
    [[nodiscard]] bool stepMesh()
    {
        if (progress_ == nullptr) {
            return true;
        }
        if (progress_->isCancelled()) {
            return false;
        }
        progress_->next(1.0);
        return true;
    }

    /**
     * @brief Returns whether the caller asked the build to stop.
     *
     * @return true when the range the build was handed is cancelled; false for an unobserved build.
     */
    bool stopRequested() const noexcept
    {
        return progress_ != nullptr && progress_->isCancelled();
    }

    /**
     * @brief Returns the scene being read.
     *
     * @return The parsed scene the builder was constructed with.
     */
    const aiScene& scene() const noexcept
    {
        return scene_;
    }

    /**
     * @brief Appends one assimp mesh's vertex data to @p sink, stopping when the caller asked to.
     *
     * The ONE place an aiMesh becomes Vine arrays: positions, the authored normals, the authored (or padded) colours,
     * the texture coordinates when the sink wants them, and the triangle corners rebased onto the vertices the sink
     * already holds. Each copying loop polls the stop request every @ref kStopPollMask items, because one channel of a
     * huge mesh is the longest stretch of work the build does.
     *
     * @param source The assimp mesh to append; a mesh without positions contributes nothing.
     * @param sink   The arrays being filled; its flags decide padding and whether coordinates are kept.
     * @return false when the caller's stop request was seen, which leaves @p sink holding part of the mesh: the caller
     *         discards it together with the build it belonged to.
     */
    [[nodiscard]] bool appendMeshAttributes(const aiMesh& source, MeshSink& sink) const
    {
        if (!source.HasPositions()) {
            return true; // nothing to append: the corners of a mesh without vertices name nothing
        }

        const auto vertex_base = static_cast<std::uint32_t>(sink.positions.size());

        sink.positions.reserve(sink.positions.size() + source.mNumVertices);
        for (unsigned int i = 0; i < source.mNumVertices; ++i) {
            if ((i & kStopPollMask) == 0U && stopRequested()) {
                return false;
            }
            const aiVector3D& v = source.mVertices[i];
            sink.positions.emplace_back(v.x, v.y, v.z);
        }

        if (source.HasNormals()) {
            sink.normals.reserve(sink.normals.size() + source.mNumVertices);
            for (unsigned int i = 0; i < source.mNumVertices; ++i) {
                if ((i & kStopPollMask) == 0U && stopRequested()) {
                    return false;
                }
                const aiVector3D& n = source.mNormals[i];
                sink.normals.emplace_back(n.x, n.y, n.z);
            }
        }
        else {
            sink.every_mesh_has_normals = false; // a zero normal is not "no normal" (see MeshSink)
        }

        if (source.HasVertexColors(0)) {
            sink.any_mesh_has_colors = true;
            sink.colors.reserve(sink.colors.size() + source.mNumVertices);
            for (unsigned int i = 0; i < source.mNumVertices; ++i) {
                if ((i & kStopPollMask) == 0U && stopRequested()) {
                    return false;
                }
                const aiColor4D& c = source.mColors[0][i];
                sink.colors.emplace_back(c.r, c.g, c.b, c.a);
            }
        }
        else if (sink.pad_missing_colors) {
            // The vertices are already in the list, so the colour array has to stay parallel to it: white modulates
            // the albedo by nothing, which is what "this mesh authors no colour" means to the shading.
            sink.colors.insert(sink.colors.end(), source.mNumVertices, vn::math::Vec4f(1.0f, 1.0f, 1.0f, 1.0f));
        }

        if (sink.keep_texcoords && source.HasTextureCoords(0)) {
            sink.texcoords.reserve(sink.texcoords.size() + source.mNumVertices);
            for (unsigned int i = 0; i < source.mNumVertices; ++i) {
                if ((i & kStopPollMask) == 0U && stopRequested()) {
                    return false;
                }
                const aiVector3D& t = source.mTextureCoords[0][i];
                sink.texcoords.emplace_back(t.x, t.y);
            }
        }

        if (source.HasFaces()) {
            sink.indices.reserve(sink.indices.size() + static_cast<std::size_t>(source.mNumFaces) * 3u);
            for (unsigned int i = 0; i < source.mNumFaces; ++i) {
                if ((i & kStopPollMask) == 0U && stopRequested()) {
                    return false;
                }
                const aiFace& face = source.mFaces[i];
                if (face.mNumIndices == 3) {
                    sink.indices.push_back(face.mIndices[0] + vertex_base);
                    sink.indices.push_back(face.mIndices[1] + vertex_base);
                    sink.indices.push_back(face.mIndices[2] + vertex_base);
                }
            }
        }
        return true;
    }

    /**
     * @brief Returns the factor that takes a source in its own units to the output unit the options name.
     *
     * Both entries share this rule, so the same source is scaled the same way whichever one reads it.
     *
     * @param diagonal The source's AABB diagonal, in source units; Auto reads the unit off it.
     * @return The factor the geometry has to be scaled by: 1.0 when the options ask for no scaling.
     */
    double unitScaleFor(double diagonal) const
    {
        if (options_.scale_mode == MeshLoader::ScaleMode::Auto) {
            const auto unit = diagonal > kMillimetreThreshold ? MeshLoader::LengthUnit::Millimeter : MeshLoader::LengthUnit::Meter;
            return static_cast<double>(options_.auto_scale_output_unit) / static_cast<double>(unit);
        }
        if (options_.scale_mode == MeshLoader::ScaleMode::Custom) {
            return options_.custom_scale_factor;
        }
        return 1.0;
    }

    /**
     * @brief Converts an assimp node matrix into a Vine one.
     *
     * Both sides multiply a matrix with a column vector and keep the translation in the fourth column, so the elements
     * travel one to one - no transpose is involved.
     *
     * @param source The assimp matrix.
     * @return The same transform in our layout.
     */
    static vn::math::Mat4d toVnMatrix(const aiMatrix4x4& source)
    {
        return vn::math::Mat4d(source.a1,
                               source.a2,
                               source.a3,
                               source.a4,
                               source.b1,
                               source.b2,
                               source.b3,
                               source.b4,
                               source.c1,
                               source.c2,
                               source.c3,
                               source.c4,
                               source.d1,
                               source.d2,
                               source.d3,
                               source.d4);
    }

    /**
     * @brief Converts an assimp colour into a Vine one.
     *
     * @param color The assimp colour.
     * @return The same colour (linear RGBA: the loader passes the file's values through).
     */
    static vn::Colorf toVnColor(const aiColor4D& color)
    {
        return vn::Colorf(color.r, color.g, color.b, color.a);
    }

  private:
    const MeshLoader::Options& options_; // The load options the scale rule reads.
    const aiScene&             scene_;   // The parsed scene; borrowed for the builder's whole life.
    vn::progress::ProgressScope* progress_{ nullptr }; // The build stage, or nullptr when unobserved.
};

/**
 * @brief Builds the flattened entry: every mesh in ONE vertex list, with the node transforms applied by assimp.
 *
 * aiProcess_PreTransformVertices has already baked the graph, so this builder walks the tree only to find the meshes
 * in scene order; materials and structure are what a caller of this entry asked to drop (see loadMerged).
 */
class MergedMeshBuilder final : private MeshBuilderBase {
  public:
    /**
     * @brief Binds the builder to the scene and the options whose scale rule it applies.
     *
     * @param options  The load options.
     * @param scene    The parsed scene.
     * @param progress The build stage, or nullptr when unobserved.
     */
    MergedMeshBuilder(const MeshLoader::Options& options, const aiScene& scene, vn::progress::ProgressScope* progress = nullptr)
      : MeshBuilderBase(options, scene, progress)
    {
        sink_.pad_missing_colors = true; // a merged entry has to fill in the meshes that author no colour
    }

    /**
     * @brief Merges the whole scene into one indexed triangle mesh.
     *
     * @return The merged mesh; its arrays are empty when the scene holds no usable mesh, and null when the caller's
     *         stop request was seen - a merge that got half way is not a mesh.
     */
    vn::sptr<Mesh> build()
    {
        if (!appendSceneGeometry(*scene().mRootNode)) {
            return {};
        }

        auto mesh = vn::make_shared<TriangleMesh>();
        mesh->setPositions(std::move(sink_.positions));
        mesh->setIndices(std::move(sink_.indices));
        // A colour array exists only when some mesh AUTHORED one; the other vertices already carry the white that
        // means "no colour channel" (see MeshSink). A partial NORMAL array is dropped instead of invented: a zero
        // normal is not "no normal", and no stage derives one from an absent channel either (the built-in smooth
        // stages READ it; the flat program's face normal comes from screen-space derivatives and needs none).
        if (sink_.any_mesh_has_colors) {
            mesh->setColors(std::move(sink_.colors));
        }
        if (sink_.every_mesh_has_normals) {
            mesh->setNormals(std::move(sink_.normals));
        }
        applyScale(*mesh);
        return mesh;
    }

  private:
    /**
     * @brief Appends the geometry of @p node and of its children, in scene order.
     *
     * @param node The node to walk; the transforms are already baked, so no matrix is threaded through.
     * @return false when the caller's stop request was seen; the caller then discards the partial sink.
     */
    [[nodiscard]] bool appendSceneGeometry(const aiNode& node)
    {
        for (unsigned int i = 0; i < node.mNumMeshes; ++i) {
            const unsigned int index = node.mMeshes[i];
            if (index < scene().mNumMeshes) {
                if (!MeshBuilderBase::appendMeshAttributes(*scene().mMeshes[index], sink_)) {
                    return false;
                }
                if (!stepMesh()) {
                    return false;
                }
            }
        }
        for (unsigned int i = 0; i < node.mNumChildren; ++i) {
            if (!appendSceneGeometry(*node.mChildren[i])) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Scales the merged vertices by the factor the load options state.
     *
     * @param mesh The mesh to scale in place; a mesh without vertices is left as it is.
     */
    void applyScale(TriangleMesh& mesh) const;

    MeshSink sink_; // The arrays being merged.
};

void MergedMeshBuilder::applyScale(TriangleMesh& mesh) const
{
    // A borrowed view is enough here: the loop below reads it before setPositions() replaces the storage.
    const auto positions = mesh.positions();
    if (positions.empty()) {
        return;
    }

    vn::math::Vec3f min = positions.front();
    vn::math::Vec3f max = positions.front();
    for (const auto& v : positions) {
        min.x = std::min(min.x, v.x);
        min.y = std::min(min.y, v.y);
        min.z = std::min(min.z, v.z);
        max.x = std::max(max.x, v.x);
        max.y = std::max(max.y, v.y);
        max.z = std::max(max.z, v.z);
    }

    const double scale_factor = unitScaleFor((max - min).length());
    if (scale_factor != 1.0) {
        Vec3fArray scaled;
        scaled.reserve(positions.size());
        for (const auto& v : positions) {
            scaled.emplace_back(static_cast<float>(v.x * scale_factor), static_cast<float>(v.y * scale_factor), static_cast<float>(v.z * scale_factor));
        }
        mesh.setPositions(std::move(scaled));
    }
}

/**
 * @brief Builds the structured entry: the node tree, one entry per mesh in its own local space, and the materials.
 *
 * Nothing is baked - a node's transform stays on the node and a mesh two nodes refer to stays one mesh - which is the
 * whole difference from MergedMeshBuilder. The model's scale is the same rule the merged entry uses, folded once into
 * the root's transform so the parts keep their places.
 */
class ModelBuilder final : private MeshBuilderBase {
  public:
    /**
     * @brief Binds the builder to the scene and the options whose scale rule it applies.
     *
     * @param options  The load options.
     * @param scene    The parsed scene.
     * @param progress The build stage, or nullptr when unobserved.
     */
    ModelBuilder(const MeshLoader::Options& options, const aiScene& scene, vn::progress::ProgressScope* progress = nullptr)
      : MeshBuilderBase(options, scene, progress)
    {}

    /**
     * @brief Builds the model from the whole scene.
     *
     * @return The model; it holds a root node and no entries when the scene carries no mesh, and null when the
     *         caller's stop request was seen - a half-built model is not a model.
     */
    vn::sptr<Model> build();

  private:
    /**
     * @brief Reads one assimp material into the concrete material type that fits it.
     *
     * assimp describes every format's material through the same generic keys, so the type is chosen by what the source
     * actually provided rather than by the format it came from. A metallic/roughness pair asks for PbrMaterial, and so
     * does a material that is not fully opaque: only PbrMaterial carries opacity, so there the shading model is the part
     * that gives way. A specular color or a shininess is PhongMaterial, which is what an MTL describes. A plain diffuse
     * color is already a ColorMaterial. A material carries its own name, so nothing keeps a name table next to it.
     *
     * @param source The assimp material.
     * @return The material; never null.
     */
    static vn::sptr<Material> makeMaterial(const aiMaterial& source);

    /**
     * @brief Builds one mesh from an assimp mesh, in the mesh's own space.
     *
     * The vertices are copied as they are: nothing is baked here, so a mesh two nodes refer to stays one mesh. Texture
     * coordinates and vertex colours are kept, because a caller that asked for the structure wants what the file held.
     *
     * @param source The assimp mesh.
     * @return The mesh, or null when the caller's stop request was seen (the whole build is discarded).
     */
    vn::sptr<Mesh> makeMesh(const aiMesh& source) const;

    /**
     * @brief Builds one entry per assimp mesh, sharing the material each mesh names.
     *
     * @return false when the caller's stop request was seen.
     */
    [[nodiscard]] bool collectEntries();

    /**
     * @brief Appends one assimp node and its children, children first.
     *
     * @param source The assimp node.
     * @param parent_world The transform of the parent chain; the node's own rides on top of it for measuring.
     * @return The index of the node that was added.
     */
    std::uint32_t appendNode(const aiNode& source, const vn::math::Mat4d& parent_world);

    /**
     * @brief Grows the model box by @p mesh placed at @p world.
     *
     * @param mesh The mesh to measure.
     * @param world The transform the vertices are placed by; the box is therefore in model space.
     */
    void growBounds(const vn::models::Mesh& mesh, const vn::math::Mat4d& world);

    /**
     * @brief Folds the load options' scale into @p root's transform, once for the whole model.
     */
    void applyScale(std::uint32_t root);

    std::vector<Model::Entry> meshes_;              // One entry per assimp mesh, in scene order.
    std::vector<Model::Node>  nodes_;               // The nodes built so far, children before parents.
    vn::math::Vec3f           min_{};               // Lower corner of the model box.
    vn::math::Vec3f           max_{};               // Upper corner of the model box.
    bool                      has_bounds_{ false }; // true once a vertex has been measured.
};

/**
 * @brief Reports whether @p source is the unnamed default material assimp's PLY loader fabricates for a polygon file
 *        with no material element.
 *
 * @details
 * - assimp's PLY loader creates no `AI_DEFAULT_MATERIAL_NAME`: when a file with faces carries no material element it
 *   invents an unnamed material with exactly white ambient, diffuse and specular, Gouraud shading and two-sided state.
 *   The exact five-property signature separates that invention from an authored PLY material element, whose missing
 *   colour channels are black rather than white (all three colours authored white is the indistinguishable case, and
 *   that white specular would fold to metallic 1 anyway).
 *
 * @param source The assimp material to inspect.
 * @return true when the material matches the fabricated unnamed default.
 */
[[nodiscard]] bool isFabricatedPlyMaterial(const aiMaterial& source)
{
    int       shading_model = 0;
    int       two_sided     = 0;
    aiColor4D ambient{};
    aiColor4D diffuse{};
    aiColor4D specular{};
    return source.mNumProperties == 5u &&
           source.Get(AI_MATKEY_SHADING_MODEL, shading_model) == AI_SUCCESS &&
           shading_model == static_cast<int>(aiShadingMode_Gouraud) &&
           source.Get(AI_MATKEY_TWOSIDED, two_sided) == AI_SUCCESS && two_sided != 0 &&
           source.Get(AI_MATKEY_COLOR_AMBIENT, ambient) == AI_SUCCESS &&
           source.Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS &&
           source.Get(AI_MATKEY_COLOR_SPECULAR, specular) == AI_SUCCESS &&
           ambient.r == 1.0f && ambient.g == 1.0f && ambient.b == 1.0f &&
           diffuse.r == 1.0f && diffuse.g == 1.0f && diffuse.b == 1.0f &&
           specular.r == 1.0f && specular.g == 1.0f && specular.b == 1.0f;
}

vn::sptr<Material> ModelBuilder::makeMaterial(const aiMaterial& source)
{
    // An importer that invents a material for a file that authored none is not describing the file: assimp's STL
    // loader creates one named AI_DEFAULT_MATERIAL_NAME with a white diffuse AND a white specular, and its PLY loader
    // creates the unnamed all-white material isFabricatedPlyMaterial() recognizes. That specular maps to metallic 1
    // in the engine's material (graphics-material.md 3.6), i.e. a perfect metal, and a metal's diffuse lobe is
    // weighted out - so an untextured solid would shade black wherever there is no environment map. "No material" is
    // a case every consumer already handles (MeshStudio's grey fallback included), so the entry keeps it rather than
    // a material the file never stated.
    aiString   name;
    const bool named = source.Get(AI_MATKEY_NAME, name) == AI_SUCCESS && name.length > 0;
    if (named && std::string_view(name.C_Str(), name.length) == AI_DEFAULT_MATERIAL_NAME) {
        return {};
    }
    if (!named && isFabricatedPlyMaterial(source)) {
        return {};
    }

    aiColor4D ambient{ 0.0f, 0.0f, 0.0f, 1.0f };
    aiColor4D diffuse{ 1.0f, 1.0f, 1.0f, 1.0f };
    aiColor4D specular{ 0.0f, 0.0f, 0.0f, 1.0f };
    float     shininess = 32.0f;
    float     opacity   = 1.0f;
    float     metallic  = 0.0f;
    float     roughness = 0.5f;

    source.Get(AI_MATKEY_COLOR_AMBIENT, ambient);
    source.Get(AI_MATKEY_COLOR_DIFFUSE, diffuse);
    const bool has_specular  = source.Get(AI_MATKEY_COLOR_SPECULAR, specular) == AI_SUCCESS;
    const bool has_shininess = source.Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS;
    const bool has_opacity   = source.Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS;
    const bool has_metallic  = source.Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS;
    const bool has_roughness = source.Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS;
    // WHICH SIDES THE SURFACE HAS, when the format states it: glTF's `material.doubleSided` reaches assimp as
    // AI_MATKEY_TWOSIDED, and an importer that found the key states either value. "Not found" is NOT "false": a
    // format that says nothing (an MTL, a plain colour) leaves the material's answer unset, and the graphics
    // conversion keeps its own default instead of culling a sheet nobody asked it to cull (see
    // models::Material::hasDoubleSided and SceneBuild).
    bool       two_sided     = false;
    const bool has_two_sided = source.Get(AI_MATKEY_TWOSIDED, two_sided) == AI_SUCCESS;

    vn::sptr<Material> material;
    if (has_metallic || has_roughness || (has_opacity && opacity < 1.0f)) {
        material = vn::make_shared<vn::models::PbrMaterial>(toVnColor(diffuse), metallic, roughness, opacity);
    }
    else if (has_specular || has_shininess) {
        material = vn::make_shared<vn::models::PhongMaterial>(toVnColor(ambient), toVnColor(diffuse), toVnColor(specular), shininess);
    }
    else {
        material = vn::make_shared<vn::models::ColorMaterial>(toVnColor(diffuse));
    }

    if (named) {
        material->setName(String::fromUtf8(std::string_view(name.C_Str(), name.length)));
    }
    if (has_two_sided) {
        material->setDoubleSided(two_sided);
    }
    return material;
}

vn::sptr<Mesh> ModelBuilder::makeMesh(const aiMesh& source) const
{
    MeshSink sink;
    sink.keep_texcoords = true; // the structured entry keeps what the file held
    if (!appendMeshAttributes(source, sink)) {
        return {}; // the caller's stop: the model this mesh belongs to is discarded, so the partial mesh is too
    }

    auto mesh = vn::make_shared<TriangleMesh>();
    mesh->setPositions(std::move(sink.positions));
    mesh->setIndices(std::move(sink.indices));
    mesh->setTexcoords(std::move(sink.texcoords));
    // One mesh was appended, so "this mesh authored the attribute" is what the sink holds: an empty array is absent.
    if (!sink.normals.empty()) {
        mesh->setNormals(std::move(sink.normals));
    }
    if (!sink.colors.empty()) {
        mesh->setColors(std::move(sink.colors));
    }
    if (source.mName.length > 0) {
        mesh->setName(String::fromUtf8(std::string_view(source.mName.C_Str(), source.mName.length)));
    }
    return mesh;
}

bool ModelBuilder::collectEntries()
{
    std::vector<vn::sptr<Material>> materials;
    materials.reserve(scene().mNumMaterials);
    for (unsigned int i = 0; i < scene().mNumMaterials; ++i) {
        const aiMaterial* const source = scene().mMaterials[i];
        materials.push_back(source != nullptr ? makeMaterial(*source) : nullptr);
    }

    meshes_.reserve(scene().mNumMeshes);
    for (unsigned int i = 0; i < scene().mNumMeshes; ++i) {
        const aiMesh* const source = scene().mMeshes[i];
        Model::Entry        entry;
        if (source != nullptr) {
            entry.mesh = makeMesh(*source);
            if (entry.mesh == nullptr) {
                return false; // the caller's stop ended a mesh conversion
            }
            if (source->mMaterialIndex < materials.size()) {
                entry.material = materials[source->mMaterialIndex];
            }
        }
        meshes_.push_back(std::move(entry));
        if (!stepMesh()) {
            return false;
        }
    }
    return true;
}

void ModelBuilder::growBounds(const vn::models::Mesh& mesh, const vn::math::Mat4d& world)
{
    for (const vn::math::Vec3f& point : mesh.positions()) {
        if (stopRequested()) {
            return; // the walk continues only to see the stop; its answer is already fixed
        }
        const auto x = static_cast<float>(world.element(0, 0) * point.x + world.element(0, 1) * point.y + world.element(0, 2) * point.z + world.element(0, 3));
        const auto y = static_cast<float>(world.element(1, 0) * point.x + world.element(1, 1) * point.y + world.element(1, 2) * point.z + world.element(1, 3));
        const auto z = static_cast<float>(world.element(2, 0) * point.x + world.element(2, 1) * point.y + world.element(2, 2) * point.z + world.element(2, 3));
        if (!has_bounds_) {
            min_        = vn::math::Vec3f(x, y, z);
            max_        = min_;
            has_bounds_ = true;
            continue;
        }
        min_.x = std::min(min_.x, x);
        min_.y = std::min(min_.y, y);
        min_.z = std::min(min_.z, z);
        max_.x = std::max(max_.x, x);
        max_.y = std::max(max_.y, y);
        max_.z = std::max(max_.z, z);
    }
}

std::uint32_t ModelBuilder::appendNode(const aiNode& source, const vn::math::Mat4d& parent_world)
{
    const vn::math::Mat4d local = toVnMatrix(source.mTransformation);
    const vn::math::Mat4d world = parent_world * local;

    std::vector<std::uint32_t> children;
    children.reserve(source.mNumChildren);
    for (unsigned int i = 0; i < source.mNumChildren; ++i) {
        children.push_back(appendNode(*source.mChildren[i], world));
    }

    std::vector<std::uint32_t> meshes;
    meshes.reserve(source.mNumMeshes);
    for (unsigned int i = 0; i < source.mNumMeshes; ++i) {
        const std::uint32_t index = source.mMeshes[i];
        if (index >= meshes_.size() || meshes_[index].mesh == nullptr) {
            continue; // an index the scene does not hold names nothing
        }
        meshes.push_back(index);
        growBounds(*meshes_[index].mesh, world);
    }

    Model::Node node;
    node.name      = source.mName.length > 0 ? String::fromUtf8(std::string_view(source.mName.C_Str(), source.mName.length)) : String{};
    node.transform = local;
    node.children  = std::move(children);
    node.meshes    = std::move(meshes);

    nodes_.push_back(std::move(node));
    return static_cast<std::uint32_t>(nodes_.size() - 1);
}

void ModelBuilder::applyScale(std::uint32_t root)
{
    if (!has_bounds_) {
        return;
    }

    const double factor = unitScaleFor((max_ - min_).length());
    if (factor == 1.0) {
        return;
    }

    nodes_[root].transform = vn::math::scale(factor) * nodes_[root].transform;
}

vn::sptr<Model> ModelBuilder::build()
{
    if (!collectEntries()) {
        return {};
    }

    const std::uint32_t root = appendNode(*scene().mRootNode, vn::math::Mat4d{});
    if (stopRequested()) {
        return {}; // a stop that arrived while the node tree was walked discards the whole build
    }

    // One factor for the whole model, folded into the root's transform: a uniform scale applied there scales the vertices
    // and the offsets between nodes alike, so the parts stay where the source put them.
    applyScale(root);

    auto model = vn::make_shared<Model>();
    model->setRoot(root);
    model->setNodes(std::move(nodes_));
    model->setMeshes(std::move(meshes_));
    return model;
}

} // namespace

const std::set<String>& MeshLoader::supportedExtensions()
{
    // Generated from the format table: the set a file picker filters on and the formats the loader actually accepts are
    // one list, so a format added to the table shows up here without a second edit - and a table that says .ply is
    // impossible to forget again, which is exactly what a hand-written copy did before.
    static const std::set<String> extensions = [] {
        std::set<String> parsed;
        for (const MeshFormat format : allFormats()) {
            parsed.insert(String::fromUtf8(std::string(formatInfo(format).extension)));
        }
        return parsed;
    }();
    return extensions;
}

MeshLoader::MeshLoader() = default;

MeshLoader::MeshLoader(Options options)
  : options_(std::move(options))
{}

MeshLoader::~MeshLoader() = default;

const MeshLoader::Options& MeshLoader::options() const noexcept
{
    return options_;
}

void MeshLoader::clearCache()
{
    (void)cache_.clear();
}

namespace
{

/**
 * @brief The value of a cache hit, or a default-constructed value on a miss.
 *
 * The loader only ever holds an in-memory cache, whose get() cannot fail; a
 * failure would be treated as a miss, which is the conservative choice if the
 * backing store ever changes.
 *
 * @param outcome Result of a cache lookup.
 * @return The cached value, or a default-constructed TValue.
 */
template <class TValue>
TValue cachedValue(vn::runtime::CacheOutcome<TValue> outcome)
{
    return outcome.ok() ? *outcome.value : TValue{};
}

/**
 * @brief Turns a stated format into the token the parser expects, or none at all.
 *
 * The parser takes an extension-shaped hint ("stl", "dae"); Unknown states nothing, which is the only honest answer
 * for a caller that let the content speak for itself.
 *
 * @param hint The format the caller stated.
 * @return The extension without its dot, or an empty string for Unknown.
 */
std::string formatHintToken(MeshFormat hint)
{
    return hint != MeshFormat::Unknown ? std::string(formatInfo(hint).extension + 1) : std::string{};
}

/**
 * @brief Whether this process can open @p file_path for reading, without reading a byte.
 *
 * @details
 * - The content fingerprint is the step that turned "the file exists but this process may not read it" into
 *   IoFailure before the parser ran. A loader with no content cache computes no fingerprint, so this probe keeps that
 *   answer in the same class instead of letting the parser report the same file as InvalidData.
 *
 * @param file_path The file to probe.
 * @return true when the file opens for reading.
 */
bool isReadableFile(const std::filesystem::path& file_path)
{
    std::ifstream probe(file_path, std::ios::binary);
    return static_cast<bool>(probe);
}

/**
 * @brief Parses a file through the byte-counting IO proxy and the cancellation handler.
 *
 * @details
 * - Both handlers are handed to @p importer, which OWNS them: it deletes our handlers and installs a default in their
 *   place, so they are gone before @p read_stage (the object they borrow) is destroyed.
 * - @p stop is the one answer both handlers latch: the caller reads requested() after the call to tell a stop from a
 *   file the parser could not read.
 *
 * @param importer    The importer that owns the handlers for the call.
 * @param path        The file to read, as the parser spells a path.
 * @param flags       The post-processing rows this entry runs.
 * @param read_stage  The stage the read reports into; its local length is the main file's size.
 * @param stop        The stop request the handlers observe and latch.
 * @return The parsed scene, owned by @p importer, or nullptr.
 */
const aiScene* importFileWithProgress(Assimp::Importer& importer, const char* path, unsigned int flags, vn::progress::ProgressScope& read_stage,
                                      StopRequest& stop)
{
    importer.SetIOHandler(new CountingIOSystem(read_stage, stop));
    importer.SetProgressHandler(new CancellationHandler(stop));

    const aiScene* const scene = importer.ReadFile(path, flags);

    // Resetting both deletes our handlers and installs defaults, so neither outlives the stage it borrows.
    importer.SetIOHandler(nullptr);
    importer.SetProgressHandler(nullptr);
    return scene;
}

/**
 * @brief Parses an in-memory image, observing cancellation.
 *
 * A memory image has no IO to interrupt, and the importers that do not call the progress hook (every format here but
 * OBJ) offer no step boundary either - so a stop during this parse lands when it returns, and the entry answers
 * Cancelled instead of a model the caller no longer wants.
 *
 * @param importer   The importer that owns the handler for the call.
 * @param bytes      The image; it is read before this returns.
 * @param token      The format hint (an extension without its dot), or empty to let the parser guess.
 * @param flags      The post-processing rows this entry runs.
 * @param scope      The stage whose cancellation is observed.
 * @param stop       The stop request the handler observes and latches.
 * @return The parsed scene, owned by @p importer, or nullptr.
 */
const aiScene* importMemoryWithProgress(Assimp::Importer& importer, std::vector<unsigned char>& bytes, const std::string& token, unsigned int flags,
                                        vn::progress::ProgressScope& scope, StopRequest& stop)
{
    importer.SetProgressHandler(new CancellationHandler(stop));

    const aiScene* const scene = importer.ReadFileFromMemory(bytes.data(), bytes.size(), flags, token.empty() ? nullptr : token.c_str());

    importer.SetProgressHandler(nullptr);
    return scene;
}

} // namespace

vn::io::Result<vn::sptr<Mesh>> MeshLoader::loadMerged(const std::filesystem::path& file_path, vn::progress::ProgressRange portion)
{
    if (formatFromPath(file_path) == MeshFormat::Unknown) {
        return vn::io::IoError::Unsupported; // the table is the read contract, so an unnamed extension is not read
    }

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::is_regular_file(file_path, ec) || ec) {
        return vn::io::IoError::NotFound;
    }
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the file could be opened
    }

    // The content cache is an OPTION: a hit answers the very object the earlier read answered, which is wrong for a
    // caller that mutates what it loads (see Options::content_cache). With it off the fingerprint is skipped too, so
    // the file is read once instead of twice.
    vn::crypto::ByteSequenceFingerprint fingerprint;
    if (options_.content_cache) {
        try {
            fingerprint = vn::crypto::ByteSequenceFingerprint(file_path);
        }
        catch (const std::exception&) {
            return vn::io::IoError::IoFailure; // a file this process may not read is not geometry either
        }
        if (auto cached = cache_.get(fingerprint); cached.ok() && cached.value->merged) {
            return cached.value->merged; // a cache hit reads nothing, so the consumed portion reports its end at once
        }
    }
    else if (!isReadableFile(file_path)) {
        return vn::io::IoError::IoFailure; // no fingerprint opened the file, so keep "unreadable" an IoFailure
    }

    std::error_code       size_ec;
    const auto            main_bytes  = std::filesystem::file_size(file_path, size_ec);
    const double          read_length = (!size_ec && main_bytes > 0) ? static_cast<double>(main_bytes) : 1.0;

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    Assimp::Importer            importer;
    bool                        cancelled = false;
    const aiScene*              scene     = nullptr;
    {
        vn::progress::ProgressScope read_stage(scope.next(kReadShare), {}, read_length);
        StopRequest                 stop(read_stage);
        scene     = importFileWithProgress(importer, reinterpret_cast<const char*>(file_path.u8string().data()), kLoadFlags, read_stage, stop);
        cancelled = stop.requested(); // also catches a stop that arrived after the last read (post-processing)
    }
    if (cancelled) {
        return vn::io::IoError::Cancelled;
    }
    if (scene == nullptr) {
        return vn::io::IoError::InvalidData; // the bytes are not a model this build can parse
    }

    vn::progress::ProgressScope build_stage(scope.next(1.0 - kReadShare), {}, static_cast<double>(scene->mNumMeshes));
    const auto                  mesh = MergedMeshBuilder(options_, *scene, &build_stage).build();
    if (mesh == nullptr) {
        return vn::io::IoError::Cancelled; // a stop seen while building is not cached as a merged mesh
    }

    if (options_.content_cache) {
        auto   cached = cachedValue(cache_.get(fingerprint));
        cached.merged = mesh;
        (void)cache_.set(fingerprint, std::move(cached), std::nullopt);
    }

    return mesh;
}

vn::io::Result<vn::sptr<Mesh>> MeshLoader::loadMerged(std::istream& in, MeshFormat hint, vn::progress::ProgressRange portion)
{
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    std::vector<unsigned char> bytes;
    {
        // A stream carries no length to divide, so its read reports as one step when it returns; probing a stream with
        // tellg/seekg to measure it would poison a non-seekable package source instead of helping it. The drain still
        // observes the stop between chunks, so a cancelled open does not read a package entry to its end.
        vn::progress::ProgressScope read_stage(scope.next(kReadShare), {}, 1.0);
        if (!drainStream(in, bytes, read_stage)) {
            return vn::io::IoError::IoFailure; // a stream that broke is not content to parse
        }
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }
    return loadMergedBytes(bytes, hint, scope.next(1.0 - kReadShare));
}

vn::io::Result<vn::sptr<Mesh>> MeshLoader::loadMergedBytes(std::vector<unsigned char>& bytes, MeshFormat hint, vn::progress::ProgressRange portion)
{
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }
    const std::string token = formatHintToken(hint);

    // The same content loaded through either entry hashes to the same fingerprint, so it is parsed once and reused.
    // A loader with no content cache hashes nothing: its caller mutates what it loads (Options::content_cache).
    vn::crypto::ByteSequenceFingerprint fingerprint;
    if (options_.content_cache) {
        fingerprint = vn::crypto::ByteSequenceFingerprint(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()));
        if (auto cached = cache_.get(fingerprint); cached.ok() && cached.value->merged) {
            return cached.value->merged; // a cache hit reads nothing, so the consumed portion reports its end at once
        }
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    // assimp parses memory rather than a stream, which is why the caller had to hand over an image in the first place.
    Assimp::Importer importer;
    StopRequest      stop(scope);
    const aiScene*   scene = importMemoryWithProgress(importer, bytes, token, kLoadFlags, scope, stop);
    if (stop.requested()) {
        return vn::io::IoError::Cancelled;
    }
    if (scene == nullptr) {
        return vn::io::IoError::InvalidData;
    }

    vn::progress::ProgressScope build_stage(scope.next(1.0), {}, static_cast<double>(scene->mNumMeshes));
    const auto                  mesh = MergedMeshBuilder(options_, *scene, &build_stage).build();
    if (mesh == nullptr) {
        return vn::io::IoError::Cancelled; // a stop seen while building is not cached as a merged mesh
    }

    if (options_.content_cache) {
        auto   cached = cachedValue(cache_.get(fingerprint));
        cached.merged = mesh;
        (void)cache_.set(fingerprint, std::move(cached), std::nullopt);
    }

    return mesh;
}

vn::io::Result<vn::sptr<Model>> MeshLoader::load(const std::filesystem::path& file_path, vn::progress::ProgressRange portion)
{
    if (formatFromPath(file_path) == MeshFormat::Unknown) {
        return vn::io::IoError::Unsupported; // the table is the read contract, so an unnamed extension is not read
    }

    std::error_code ec;
    if (file_path.empty() || !std::filesystem::is_regular_file(file_path, ec) || ec) {
        return vn::io::IoError::NotFound;
    }
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled; // stopped before the file could be opened
    }

    // The content cache is an OPTION: a hit answers the very object the earlier read answered, which is wrong for a
    // caller that mutates what it loads (see Options::content_cache). With it off the fingerprint is skipped too, so
    // the file is read once instead of twice.
    vn::crypto::ByteSequenceFingerprint fingerprint;
    if (options_.content_cache) {
        try {
            fingerprint = vn::crypto::ByteSequenceFingerprint(file_path);
        }
        catch (const std::exception&) {
            return vn::io::IoError::IoFailure;
        }
        if (auto cached = cache_.get(fingerprint); cached.ok() && cached.value->model) {
            return cached.value->model; // a cache hit reads nothing, so the consumed portion reports its end at once
        }
    }
    else if (!isReadableFile(file_path)) {
        return vn::io::IoError::IoFailure; // no fingerprint opened the file, so keep "unreadable" an IoFailure
    }

    std::error_code       size_ec;
    const auto            main_bytes  = std::filesystem::file_size(file_path, size_ec);
    const double          read_length = (!size_ec && main_bytes > 0) ? static_cast<double>(main_bytes) : 1.0;

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    Assimp::Importer            importer;
    bool                        cancelled = false;
    const aiScene*              scene     = nullptr;
    {
        vn::progress::ProgressScope read_stage(scope.next(kReadShare), {}, read_length);
        StopRequest                 stop(read_stage);
        scene     = importFileWithProgress(importer, reinterpret_cast<const char*>(file_path.u8string().data()), kModelFlags, read_stage, stop);
        cancelled = stop.requested(); // also catches a stop that arrived after the last read (post-processing)
    }
    if (cancelled) {
        return vn::io::IoError::Cancelled;
    }
    if (scene == nullptr) {
        return vn::io::IoError::InvalidData;
    }

    vn::progress::ProgressScope build_stage(scope.next(1.0 - kReadShare), {}, static_cast<double>(scene->mNumMeshes));
    auto                        model = ModelBuilder(options_, *scene, &build_stage).build();
    if (model == nullptr) {
        return vn::io::IoError::Cancelled; // a stop seen while building is not cached as a model
    }
    return cacheModel(fingerprint, std::move(model));
}

vn::io::Result<vn::sptr<Model>> MeshLoader::load(std::istream& in, MeshFormat hint, vn::progress::ProgressRange portion)
{
    if (portion.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    std::vector<unsigned char> bytes;
    {
        // A stream carries no length to divide, so its read reports as one step when it returns; probing a stream with
        // tellg/seekg to measure it would poison a non-seekable package source instead of helping it. The drain still
        // observes the stop between chunks, so a cancelled open does not read a package entry to its end.
        vn::progress::ProgressScope read_stage(scope.next(kReadShare), {}, 1.0);
        if (!drainStream(in, bytes, read_stage)) {
            return vn::io::IoError::IoFailure; // a stream that broke is not content to parse
        }
    }
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }
    return loadBytes(bytes, hint, scope.next(1.0 - kReadShare));
}

vn::io::Result<vn::sptr<Model>> MeshLoader::loadBytes(std::vector<unsigned char>& bytes, MeshFormat hint, vn::progress::ProgressRange portion)
{
    if (bytes.empty()) {
        return vn::io::IoError::InvalidData;
    }
    const std::string token = formatHintToken(hint);

    // The same content loaded through either entry hashes to the same fingerprint, so it is parsed once per entry.
    // A loader with no content cache hashes nothing: its caller mutates what it loads (Options::content_cache).
    vn::crypto::ByteSequenceFingerprint fingerprint;
    if (options_.content_cache) {
        fingerprint = vn::crypto::ByteSequenceFingerprint(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()));
        if (auto cached = cache_.get(fingerprint); cached.ok() && cached.value->model) {
            return cached.value->model; // a cache hit reads nothing, so the consumed portion reports its end at once
        }
    }

    vn::progress::ProgressScope scope(std::move(portion), {}, 1.0);
    if (scope.isCancelled()) {
        return vn::io::IoError::Cancelled;
    }

    // assimp parses memory rather than a stream, which is why the caller had to hand over an image in the first place.
    Assimp::Importer importer;
    StopRequest      stop(scope);
    const aiScene*   scene = importMemoryWithProgress(importer, bytes, token, kModelFlags, scope, stop);
    if (stop.requested()) {
        return vn::io::IoError::Cancelled;
    }
    if (scene == nullptr) {
        return vn::io::IoError::InvalidData;
    }

    vn::progress::ProgressScope build_stage(scope.next(1.0), {}, static_cast<double>(scene->mNumMeshes));
    auto                        model = ModelBuilder(options_, *scene, &build_stage).build();
    if (model == nullptr) {
        return vn::io::IoError::Cancelled; // a stop seen while building is not cached as a model
    }
    return cacheModel(fingerprint, std::move(model));
}

vn::sptr<Model> MeshLoader::cacheModel(const vn::crypto::ByteSequenceFingerprint& fingerprint, vn::sptr<Model> model)
{
    if (fingerprint) {
        auto   cached = cachedValue(cache_.get(fingerprint));
        cached.model = model;
        (void)cache_.set(fingerprint, std::move(cached), std::nullopt);
    }
    return model;
}

VN_MESHIO_NS_END
