#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/math/Matrix4x4.hpp>

#include "Geometry.hpp"
#include "MaterialBinding.hpp"
#include "MaterialDescription.hpp"
#include "RenderState.hpp"
#include "ShaderProgram.hpp"
#include "Topology.hpp"

VN_GRAPHICS_NS_BEGIN

namespace detail
{
class DrawBatchBake;
}

using vn::math::Mat4d;

/**
 * @brief ONE vertex attribute of a batch recipe's vertex layout: shader location and scalar component count.
 *
 * @details
 * - It is the pipeline-relevant part of a geometry's channel declaration (the binding stride is `components * 4` and
 *   the binding ordinal is the position in the list, so these two values plus order fully state the layout).
 * - Stream addresses and offsets are per-record facts, not layout facts: two geometries with the same channels but
 *   different buffers share a recipe and split into backend runs.
 */
struct VN_GRAPHICS_API DrawBatchLayoutEntry {
    std::uint32_t location{ 0 };   ///< Shader attribute location.
    std::uint32_t components{ 0 }; ///< Scalar components per vertex (1..4).

    /** @brief Compares every field. */
    friend bool operator==(const DrawBatchLayoutEntry& lhs, const DrawBatchLayoutEntry& rhs) noexcept = default;
};

/**
 * @brief The complete vertex-input layout of a batch recipe, in binding order.
 */
struct VN_GRAPHICS_API DrawBatchLayout {
    std::vector<DrawBatchLayoutEntry> attributes{}; ///< One event per non-empty geometry channel, in binding order.

    /** @brief Compares the complete layout. */
    friend bool operator==(const DrawBatchLayout& lhs, const DrawBatchLayout& rhs) noexcept = default;
};

/**
 * @brief THE UNIFORM, PIPELINE-RELEVANT PART of a batch: every record in the batch draws with this recipe.
 *
 * @details
 * - It names content-table SLOTS, not copied descriptions: a material or program value edit changes the content table
 *   under a reused selection without rewriting every recipe. The backend resolves the current descriptions through
 *   `DrawBatchList::materialDescription` / `programDescription` when it plans the batch.
 * - `authored_state` is the content-authored render state BEFORE a material's two-sided statement; the backend applies
 *   that statement from the current material description (`applyMaterialSides`), so a value edit changes culling
 *   without re-selecting the view.
 * - It contains no Vulkan type and no target compatibility: those belong to the backend's plan.
 */
struct VN_GRAPHICS_API DrawBatchRecipe {
    std::uint32_t program_slot{ 0 };           ///< Slot in the batch list's program table (0 = default program).
    std::uint32_t material_slot{ 0 };          ///< Slot in the batch list's material table (0 = default material).
    RenderState   authored_state{};            ///< Content-authored render state (material sides not applied yet).
    Topology      topology{ Topology::Triangles }; ///< Effective primitive assembly (before a pass topology override).
    DrawBatchLayout vertex_layout{};           ///< Vertex-input layout recipe.
    bool          transparent{ false };        ///< Whether the draw belongs in the transparent queue.
    bool          instanced{ false };          ///< Whether records carry an instance stream (false in this version).

    /** @brief Compares every recipe fact. */
    friend bool operator==(const DrawBatchRecipe& lhs, const DrawBatchRecipe& rhs) noexcept = default;

    /**
     * @brief Hashes every field @ref operator== reads.
     *
     * @return A hash suitable for recipe-keyed maps; equality still decides collisions.
     */
    std::size_t hash() const noexcept;
};

/**
 * @brief ONE placement of a batch: the per-record facts that vary inside a recipe.
 *
 * @details
 * - Deliberately compact (one 4x4 model matrix plus four scalars/flags) and free of descriptions: geometry, material
 *   and program descriptions live once in the list's content table and recipe.
 * - `geometry_slot` indexes the list's geometry table; `primitive_index` names the primitive inside that geometry.
 * - `reverses_winding` is the record's model determinant sign, precomputed at selection so the backend need not
 *   recompute it per record.
 */
struct VN_GRAPHICS_API DrawBatchRecord {
    Mat4d          model_matrix{};          ///< World-space model matrix.
    std::uint32_t  geometry_slot{ 0 };      ///< Geometry content slot in the owning list.
    std::uint32_t  primitive_index{ 0 };    ///< Primitive ordinal inside that geometry.
    float          opacity{ 1.0F };         ///< Effective opacity after the fold and material alpha mode.
    bool           reverses_winding{ false }; ///< Whether the placement mirrors the authored winding.

    /** @brief Compares every field. */
    friend bool operator==(const DrawBatchRecord& lhs, const DrawBatchRecord& rhs) noexcept = default;
};

/**
 * @brief ONE batch: a recipe and the ordered records in the owning list that draw with it.
 *
 * @details
 * - The record span is BORROWED from the `DrawBatchList` that returned the batch and stays valid while that list lives.
 * - Record order inside a batch is the derived order (order-sensitive draws stay in exact order; order-independent
 *   opaque records keep their within-recipe tie order).
 */
struct VN_GRAPHICS_API DrawBatch {
    DrawBatchRecipe                  recipe{};  ///< Uniform recipe shared by every record.
    std::span<const DrawBatchRecord> records{}; ///< Borrowed records, in draw order within the batch.

    /** @brief Compares recipe and borrowed record sequence by value. */
    bool operator==(const DrawBatch& other) const noexcept;
};

/**
 * @brief BACKEND-NEUTRAL SELECTION RESULT: recipes, compact records and ordered batches over one immutable content table.
 *
 * @details
 * - IT IS A PURE DERIVATION: `selectDrawBatches` creates it from a published `SceneSnapshot` and a `View`; it names no
 *   live scene, node, material or geometry object on its readable surface and contains no backend type. The content
 *   accessors return borrowed descriptions from the list's immutable snapshot of content-table values.
 * - IT IS IMMUTABLE ONCE BUILT. Records and batches are shared by every pass of a frame that draws the view; the
 *   backend only reads them. A value-only publication can bind a new content table to the same record/batch storage
 *   (`selectionRevision` unchanged, `contentRevision` new) without rebuilding the selection.
 * - `batches()` are in derived draw order. Within one batch the records are in the order the backend must issue them;
 *   recipes that share order-independent opaque state are grouped only inside a `(draw_order, layer, opaque)` segment.
 *
 * @warning The borrowed spans and description pointers are valid only while this object lives.
 */
class VN_GRAPHICS_API DrawBatchList final {
  private:
    struct Storage;

  public:
    /** @brief Builds an empty list (valid, draws nothing). */
    DrawBatchList();
    /** @brief Releases this reference to the immutable storage. */
    ~DrawBatchList();

    /**
     * @brief Shares the immutable storage of @p other.
     *
     * @param other The list whose storage is shared.
     */
    DrawBatchList(const DrawBatchList&) noexcept;
    /** @brief Replaces this reference with a shared reference to @p other's storage. */
    DrawBatchList& operator=(const DrawBatchList&) noexcept;
    /**
     * @brief Takes over @p other's storage reference, leaving @p other empty.
     *
     * @param other The list whose reference is taken.
     */
    DrawBatchList(DrawBatchList&&) noexcept;
    /** @brief Releases this reference and takes over @p other's storage reference. */
    DrawBatchList& operator=(DrawBatchList&&) noexcept;

  public:
    /**
     * @brief Answers whether this list holds no drawable records.
     *
     * @return true when no record is present.
     */
    bool empty() const noexcept;

    /**
     * @brief Gets all records, in derived draw order.
     *
     * @return Borrowed record span valid while this list lives.
     */
    std::span<const DrawBatchRecord> records() const noexcept;

    /**
     * @brief Gets all batches, in derived draw order.
     *
     * @return Borrowed batch span valid while this list lives.
     */
    std::span<const DrawBatch> batches() const noexcept;

    /**
     * @brief Gets the geometry description of @p geometry_slot.
     *
     * @param geometry_slot Slot ordinal from a record's `geometry_slot`.
     * @return Shared immutable description, or null when the slot holds none.
     */
    sptr<const GeometryDescription> geometryDescription(std::uint32_t geometry_slot) const;

    /**
     * @brief Gets the material description of @p material_slot.
     *
     * @param material_slot Slot ordinal from a recipe's `material_slot`.
     * @return Shared immutable description; null means the engine's default material.
     */
    sptr<const MaterialDescription> materialDescription(std::uint32_t material_slot) const;

    /**
     * @brief Gets the material binding of @p material_slot.
     *
     * @param material_slot Slot ordinal from a recipe's `material_slot`.
     * @return Owned binding value (an empty binding for the default material).
     */
    MaterialBinding materialBinding(std::uint32_t material_slot) const;

    /**
     * @brief Gets the program description of @p program_slot.
     *
     * @param program_slot Slot ordinal from a recipe's `program_slot`.
     * @return Shared immutable description; null means no per-draw program.
     */
    sptr<const ShaderProgramDescription> programDescription(std::uint32_t program_slot) const;

    /**
     * @brief Gets the selection revision this batch content is valid for.
     *
     * @return Monotonic selection revision of the source snapshot.
     */
    std::uint64_t selectionRevision() const noexcept;

    /**
     * @brief Gets the content-table revision this list binds.
     *
     * @return Monotonic content revision of the source snapshot.
     */
    std::uint64_t contentRevision() const noexcept;

    /**
     * @brief Whether the selected batches depend on the device-pixel viewport.
     *
     * @return true when a reached per-view placement declares `ViewAndViewport`.
     */
    bool viewportUsed() const noexcept;

    /**
     * @brief Whether this list's opaque grouping assumed a pass whose depth policy is `TestAndWrite`.
     *
     * @details
     * - Opaque recipe grouping is order-independent either unconditionally (the content authored explicit
     *   depth-test+depth-write+strict-closer state and no blend) or only under the default content depth policy
     *   `TestAndWrite`. When this method is true at least one grouped opaque run relied on that default (several
     *   recipes were regrouped across each other), so a pass with `TestOnly` or `Disabled` depth must not execute the
     *   pre-grouped list: it would change which opaque surface wins. A `TestAndWrite` pass satisfies the assumption.
     *
     * @return true when a pass with a non-TestAndWrite depth policy must refuse the list.
     */
    bool requiresDepthTestAndWrite() const noexcept;

  private:
    explicit DrawBatchList(std::shared_ptr<const Storage> storage) noexcept;

  private:
    std::shared_ptr<const Storage> storage_{};

    friend class detail::DrawBatchBake;
};

VN_GRAPHICS_NS_END
