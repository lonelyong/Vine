#pragma once
#include "graphics_global.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/Ptr.hpp>

#include "ContentId.hpp"
#include "DescriptionCache.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief Kind of a shader stage.
 */
enum class ShaderStageType : std::uint8_t
{
    Vertex,   // Vertex shader.
    Fragment, // Fragment (pixel) shader.
    Compute,  // Compute shader (reserved).
};

/**
 * @brief One shader stage: a GLSL source with an entry point.
 *
 * @details
 * - A value type aggregating the authored source of a single stage. The SDK is backend-agnostic and never
 *   compiles; the render backend compiles the GLSL to SPIR-V at run time (with a GLSL compiler such as
 *   glslang) or consumes pre-compiled SPIR-V supplied through the program.
 */
struct VN_GRAPHICS_API ShaderStage {
    ShaderStageType type = ShaderStageType::Vertex; // Stage kind.
    String          source;                         // GLSL source for the stage.
    String          entryPoint = u8"main";          // Entry function name.

    /** @brief Compares the stage kind, source and entry point by value. */
    bool operator==(const ShaderStage& other) const = default;
};

/**
 * @brief ONE program's text as an immutable VALUE: its identity, the revision it was read at, and its stages.
 *
 * @details
 * - THE PROGRAM'S HALF OF THE FRAME'S VALUE CHANNEL, the same shape as `GeometryDescription` and
 *   `MaterialDescription`: what crosses to a side that records the frame is this value, not the live program.
 * - IT NAMES ITSELF. The id travels with the text because a frame in flight keys its compiled variants by
 *   `(id, revision)` and cannot ask the object for either half on the thread that records (see ContentId.hpp).
 * - ONE PER REVISION: `ShaderProgram::description()` returns the cached instance for the program's current revision,
 *   so frames with no text edit share one object. A stage edit is a NEW value at the next publication boundary
 *   (see `Scene::beginEdit` and `.ai/design/graphics-threading.md`).
 * - `name` is diagnostics only (a program whose text is refused still has a name); it is taken with the text because
 *   the recorder no longer reads the object. A rename does not move the revision, so a cached description keeps the
 *   name it was built with - the same visibility the name had when the facts were described per revision.
 * - IT NAMES ITS OWN END. A cache that keys a compiled row by this value's IDENTITY holds a `wptr` of it,
 *   never a share: the weak handle keeps nothing alive, so the row can learn that this text ended, while the identity
 *   and revision the row's pipelines are keyed by travel with it as a `ContentRef`.
 * - THREAD [ANY-THREAD VALUE]: every field is set by the constructor and read-only afterwards, so concurrent
 *   readers need no lock; the type has no mutator.
 */
class VN_GRAPHICS_API ShaderProgramDescription final {
  public:
    /**
     * @brief Constructs a description.
     *
     * @param id       The program identity the text belongs to.
     * @param revision The program revision the text was read at.
     * @param name     The program name at that revision (diagnostics only).
     * @param stages   The stages, in addition order.
     */
    ShaderProgramDescription(ProgramId id, std::uint64_t revision, String name, std::vector<ShaderStage> stages);

    /** @brief Destroys the description; the weak monitor block outlives it until the last weak handle drops. */
    ~ShaderProgramDescription();

    /**
     * @brief Gets the program identity.
     *
     * @return The program identity.
     */
    ProgramId id() const noexcept;

    /**
     * @brief Gets the revision the text was read at.
     *
     * @return The revision the text was read at.
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets this value's identity: the program's id and the revision the text was read at.
     *
     * @details
     * - THE KEY A RESIDENCY TABLE USES, spelled once for all three description kinds (`G6`): the id and the revision
     *   are already here, so this is the one-line form of `contentRefOf(id(), revision())` a consumer does not have to
     *   spell itself - and it cannot disagree with the value it is read from.
     *
     * @return The ref the value was built for.
     */
    ContentRef ref() const noexcept;

    /**
     * @brief Gets the program name at that revision (diagnostics only).
     *
     * @return The program name at that revision (diagnostics only).
     */
    const String& name() const noexcept;

    /**
     * @brief Gets the stages, in addition order.
     *
     * @return The stages, in addition order.
     */
    std::span<const ShaderStage> stages() const noexcept;

  private:
    ProgramId                id_;
    std::uint64_t            revision_;
    String                   name_;
    std::vector<ShaderStage> stages_;
};

/**
 * @brief Backend-agnostic, user-authored shader program (a set of stages).
 *
 * @details
 * - The thin programmable-shading handle: it groups the GLSL sources of the stages (vertex + fragment
 *   today) that replace the engine's default program for the objects it is bound to. Parameters, texture
 *   slots and pass-level inputs are layered on later (see .ai/design/graphics-rendering.md).
 * - A Geometry whose program() is null uses the session's default content program (material driven) -
 *   zero regression.
 * - THREAD [CONTENT THREAD] (default): stage/name edits and live reads belong to the owning content thread.
 *   `description()` / `cachedDescription()` are `THREAD [ANY-THREAD LOCKED]`: the per-revision value is
 *   built/read under its cache lock, so several threads may describe one program and get the same immutable value
 *   (C22).
 */
class VN_GRAPHICS_API ShaderProgram : public Object {
    VN_OBJECT_META_DECL;

  public:
    /** @brief Constructs an empty program (no stages). */
    ShaderProgram();
    ~ShaderProgram();

  public:
    /** @brief Gets this program's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION, released with the object, so a table that outlived the program reads "gone"
     *   instead of resolving to whatever is built at the same address next (see ContentId.hpp).
     * - THE NAME IS NOT THE IDENTITY (see name()): two programs may share a name, and a rename keeps the identity.
     * - A program edit (addStage / clearStages / replaceStages / setStage) keeps the identity and moves
     *   `revision()`, so a frame in flight names the same program at the revision it recorded.
     *
     * @return The program id; never null for a constructed program.
     */
    ProgramId id() const noexcept;

    /** @brief Gets the program name.
     *
     * @return The name (empty when never set).
     */
    String name() const;

    /** @brief Sets the program name.
     *
     * @details
     * - A NAME IS DIAGNOSTICS, NOT CONTENT: the revision does not move, so compiled shader sets / pipelines stay
     *   cached. An already-built ShaderProgramDescription keeps the name it was built with (the value is a snapshot
     *   at that revision); `name()` answers the live name immediately.
     *
     * @param name New program name.
     */
    void setName(const String& name);

    /** @brief Appends a shader stage, bumping the content revision once.
     *
     * @param stage Stage to add (its source is kept by value).
     */
    void addStage(const ShaderStage& stage);

    /** @brief Removes every stage; clearing an empty list is a no-op and bumps nothing. */
    void clearStages();

    /** @brief Replaces all stages at once (bumps the content revision only when the list changes).
     *
     * @details
     * - The edit-path entry point for hot-reloading an authored shader: the backend keys its cached compiled
     *   ShaderSet / pipeline variants by this revision.
     * - Replacing the list with an equal list is a no-op, so a watcher that re-reads an unchanged shader file does
     *   not invalidate compiled pipelines.
     *
     * @param stages New stage list.
     */
    void replaceStages(const std::vector<ShaderStage>& stages);

    /** @brief Replaces the stage at @p index (bumps the content revision when the stage changes).
     *
     * @details
     * - Lets an editor patch a single stage's source without rebuilding the stage list. An out-of-range index is a
     *   caller error and throws rather than returning false; re-stating the same stage is a no-op.
     *
     * @param index Index of the stage to replace; must be below stageCount().
     * @param stage Replacement stage.
     * @throws std::out_of_range when @p index is at or past stageCount().
     */
    void setStage(std::size_t index, const ShaderStage& stage);

    /** @brief Gets the program's content revision.
     *
     * @details
     * - Bumped once by every accepted stage change (addStage / clearStages / replaceStages / setStage); a no-op
     *   assignment leaves it alone. Backends use it to detect that a retained program object's content changed, so
     *   compiled shader sets / pipeline variants built from the old content are rebuilt.
     *
     * @return Monotonic content revision (starts at 0).
     */
    std::uint64_t revision() const;

    /** @brief Gets the number of stages in the program.
     *
     * @return The stage count.
     */
    std::size_t stageCount() const;

    /** @brief Gets the stage at @p index.
     *
     * @param index Stage index.
     * @return Stage, or null when out of range.
     */
    rptr<const ShaderStage> stage(std::size_t index) const;

    /** @brief Gets all stages (read-only).
     *
     * @return The stages, in addition order.
     */
    const std::vector<ShaderStage>& stages() const;

    /**
     * @brief Gets the program's text as an immutable value, building it when the revision moved.
     *
     * @details
     * - THE CONVERSION, the same shape as `Geometry::description()` and `Material::description()`: call it where
     *   the program may still be read (the publish that copies a scene's rows, a pass describing itself). It caches,
     *   so the second call in a revision is an integer compare.
     * - What the RECORDING side reads is the value handed to it (`DrawItem::program_description`,
     *   `PassDraw::program_override_description`), never this call: a program edit must reach a frame at a
     *   publication boundary, not in the middle of one (design graphics-threading.md).
     *
     * - THREAD [ANY-THREAD LOCKED]: measures, compares and builds under the description cache's lock, so concurrent
     *   readers of one revision share the one immutable value; edits remain content-thread acts.
     *
     * @return The cached description for the current revision.
     */
    sptr<const ShaderProgramDescription> description() const;

    /**
     * @brief Gets the text this program already published, WITHOUT building one - null when the revision moved since
     *        it was built.
     *
     * @details
     * - THE READ-ONLY FACE of description(): it answers the value the cache holds, and never measures into it or builds
     *   one, so a caller that must not write the cache (and must not pay for a description it may be about to drop)
     *   asks this.
     * - The consumer is the release path: `RenderDevice::releaseContent(ShaderProgram)` names the entry this object
     *   already left, which is the cached value - a revision nobody has described has nothing resident to release.
     *
     * - THREAD [ANY-THREAD LOCKED]: reads the cache under its lock and never builds into it.
     *
     * @return The value built for the current revision, or null when the revision moved since it was built.
     */
    sptr<const ShaderProgramDescription> cachedDescription() const noexcept;

  private:
    ProgramId                id_;
    String                   name_;
    std::vector<ShaderStage> stages_;
    std::uint64_t            revision_ = 0;
    /// The text as a value, rebuilt only when revision_ moves (see description()); several threads may describe one
    /// program at the same time and get ONE value (detail::DescriptionCache).
    mutable detail::DescriptionCache<ShaderProgramDescription> description_;
};

VN_GRAPHICS_NS_END
