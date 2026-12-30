#pragma once

#include "graphics_global.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <vine/Object.hpp>
#include <vine/imaging/Image.hpp>
#include <vine/imaging/PixelFormat.hpp>
#include <vine/Ptr.hpp>

#include "ContentId.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief A texture the renderer samples: a description plus the CPU images that fill it.
 *
 * @details
 * - Holds the sampling-facing facts (kind, size, pixel format, mip count) and the source images that fill
 *   it, one per face. The description stands on its own so a texture can be created once and filled face
 *   by face, and a source image must MATCH the description - a mismatch is rejected where it is made, not
 *   discovered at upload time.
 * - Not an `imaging::Image` (pixels in CPU memory, knowing nothing about sampling), and not the GPU object
 *   either: like `RenderTarget`, this is a LOGICAL description that owns no GPU resource and no device
 *   handle - the backend that can create textures materialises it, which is what lets a pipeline be built,
 *   validated and tested with no device present.
 * - KINDS: `D2` is one 2D image; `Cube` is six, each a 2D image with its own mip chain. Larger kinds
 *   (1D, 3D, arrays) are deliberately absent until something needs them - adding one means answering what
 *   `layerCount()` means for it.
 * - THREAD [CONTENT THREAD] (default): fills (`setLayer` and the named subclass fill helpers) and host-side
 *   reads belong to the content thread. A fill is a frame-boundary edit exactly like `Buffer::Edit`: call it
 *   before `RenderEngine::frame()` or from a `FrameUpdate::onFrame()` callback (graphics-threading.md 2.4 / C30),
 *   never while a frame that uploads this texture is still answering. The frame's engine half reads `layer`,
 *   `ref` and `revision` on its own thread during upload, which is safe only under that same frame-boundary rule.
 *   `revision()` and `ref()` are atomic; `ref()` reads the revision once so the ref names the pixels this
 *   texture holds at that instant.
 *
 * @note
 * - This is the IMPORTED / SAMPLED side of an image: a pass reads it through `ImageInput::byTexture` (with an
 *   optional Sampler) and a material can sample it through a texture slot. An image PRODUCED by a pass is an
 *   ImageRef (a RenderTarget plus an attachment) and is read through `ImageInput::byImage` / `byTarget` or by name;
 *   the two are different roots with different lifetimes and are not interchangeable where a `Texture` is required
 *   (a material texture slot or `byTexture`).
 * - IT NAMES ITSELF, AND ITS OWN END. A `Texture` mints a `TextureId` at construction and carries `(id, revision)`
 *   (`ref()`), which is what a backend keys its uploaded image by: the id never names a later object, so a texture
 *   the allocator places at a recycled address is a different key rather than a row that has to be re-validated.
 *   A cache that names this object holds a `wptr` of it, never a share: a share would keep the texture
 *   alive for as long as the image is cached, so the cache could never learn that the host let go, while a weak handle
 *   answers that without owning (see `wptr`).
 */
class VN_GRAPHICS_API Texture : public Object {
    VN_OBJECT_META_DECL;

  public:
    /** @brief How many images of which arrangement a texture is made of. */
    enum class Kind : std::uint8_t
    {
        D2,   // One 2D image.
        Cube, // Six 2D images, one per cube face.
    };

  protected:
    /**
     * @brief Describes a texture, with every face left unfilled.
     *
     * @details
     * - The texture starts incomplete: a description is not content, and the faces are filled separately.
     *
     * @note
     * - PROTECTED because a kind is a TYPE here rather than a constructor argument: a public kind-taking
     *   constructor would let a caller describe a cube through a path that skips whatever invariants the
     *   named type carries (square faces; faces addressed by name rather than by an index whose meaning
     *   only Vulkan's layer order defines).
     *
     * @param kind      How many images the texture is made of.
     * @param width     Width in pixels of every face; must be positive.
     * @param height    Height in pixels of every face; must be positive.
     * @param format    Byte layout of one pixel; must be a format with a non-zero pixel size.
     * @param mip_count Number of mip levels including the base level; must lie in
     *                  `[1, Image::mipCapacity(width, height)]`.
     * @throws std::invalid_argument if any of the above is violated.
     */
    Texture(Kind kind, int width, int height, imaging::PixelFormat format, int mip_count = 1);

  public:
    /**
     * @brief Destroys the texture and releases its identity.
     *
     * @details
     * - THE ID IS RELEASED IN THE BODY, before any member is destroyed: a table that read "gone" never finds
     *   the id naming anything but this object, and the slot's next occupant carries a new generation.
     */
    ~Texture() override;

  public:
    /**
     * @brief Gets this texture's identity.
     *
     * @details
     * - ALLOCATED AT CONSTRUCTION'S LAST LINE, released with the object, so a table that outlived the texture reads
     *   "gone" instead of resolving to whatever is built at the same address next (see ContentId.hpp).
     *
     * @return The texture id; never null for a constructed texture.
     */
    TextureId id() const noexcept;

    /**
     * @brief Gets this texture's identity as `(id, revision)`: the key a residency table uses.
     *
     * @details
     * - THE REVISION IS READ ONCE, with the same acquire the backend's frame thread takes (see revision()): a caller
     *   that uploads the ref it was handed uploads exactly the pixels that ref names.
     * - THREAD [ANY-THREAD VALUE]: the id is fixed at construction and the revision is one atomic acquire read, so
     *   the frame thread may take the key while the content thread owns the texture's fill boundary.
     *
     * @return The ref of the values this texture holds now.
     */
    ContentRef ref() const noexcept;

  public:
    /**
     * @brief Gets a stable, human-readable name for a kind, for diagnostics.
     *
     * @param kind Kind to name.
     * @return The kind's name, or `"Unknown"` for an out-of-range value.
     */
    static const char* kindName(Kind kind) noexcept;

    /**
     * @brief Gets the kind this texture was described with.
     *
     * THE ONE STORED KIND: the named subclass (`Texture2D` / `CubeMap`) passes it to the protected constructor, so
     * there is no second subclass answer to override. A NAMING fact, not the one a consumer branches on: a backend
     * that needs to know how much to upload asks `layerCount()`, so adding a kind means adding a type rather than
     * editing every switch.
     *
     * @return The kind.
     */
    Kind kind() const noexcept;

    /**
     * @brief Gets the width in pixels of every face.
     *
     * All faces share the size, so there is one width for the texture rather than one per face.
     *
     * @return The width in pixels.
     */
    int width() const noexcept;

    /**
     * @brief Gets the height in pixels of every face.
     *
     * @return The height in pixels.
     */
    int height() const noexcept;

    /**
     * @brief Gets the byte layout of one pixel.
     *
     * All faces and all mip levels share it.
     *
     * @return The pixel format this texture was described with.
     */
    imaging::PixelFormat format() const noexcept;

    /**
     * @brief Gets how many mip levels every face has.
     *
     * @return The mip count, always at least 1.
     */
    int mipCount() const noexcept;

    /**
     * @brief Fills one layer with its source image, or clears it.
     *
     * A source image must agree with the description on format, size and mip count, because the texture
     * would otherwise describe something other than what it is filled with — a state the backend could only
     * discover by uploading the wrong amount of data.
     *
     * @details
     * - THREAD [CONTENT THREAD]: belongs to the content thread, at a frame boundary (before `RenderEngine::frame()`
     *   or inside a `FrameUpdate::onFrame()` callback); never while a frame uploading this texture is answering.
     * - A fill replaces the layer's image pointer and then releases `revision()`, so a reader that acquires the new
     *   revision sees the image written before the fill returned.
     *
     * @param layer Layer index in `[0, layerCount())` (a cube's layers are its faces, in Face order).
     * @param image The image filling this layer, or null to clear the layer.
     * @throws std::out_of_range if @p layer is outside `[0, layerCount())`.
     * @throws std::invalid_argument if @p image does not match the description.
     */
    void setLayer(int layer, sptr<const imaging::Image> image);

    /**
     * @brief States whether one layer holds a source image.
     *
     * @param layer Layer index; an out-of-range index yields false.
     * @return true when the layer exists and is filled.
     */
    bool hasLayer(int layer) const noexcept;

    /**
     * @brief States whether every face holds a source image.
     *
     * A complete texture is what the backend can upload; an incomplete one is a description still being
     * filled, which is why this is reported rather than prevented.
     *
     * @return true when no face is empty.
     */
    bool isComplete() const noexcept;

    /**
     * @brief Gets the content revision.
     *
     * Bumped by every fill of a face, so retained backend state can tell "the same texture, still the same
     * pixels" from "the same texture, new pixels".
     * A pointer alone cannot: a backend caches the uploaded image per texture ADDRESS, so without a
     * revision a re-filled texture would keep sampling the old upload — the same failure the shader
     * program's revision exists to prevent.
     *
     * @details
     * - ATOMIC with an ACQUIRE read: the backend reads this on the frame's thread after the content thread's fill
     *   returned (the frame-boundary rule keeps the two from overlapping, see setLayer), and a reader that observes
     *   a new revision has the pixels written before that fill returned. Every fill stores with release.
     * - THREAD [ANY-THREAD VALUE]: the atomic counter is safe to read from any thread; it orders the fill's write
     *   to a later reader, it does not make a concurrent `layer()` read or fill safe.
     *
     * @return Monotonic revision counter (starts at 0).
     */
    std::uint64_t revision() const noexcept;

    /**
     * @brief Gets how many images this texture is filled from.
     *
     * The one question a consumer that does not care WHICH kind it holds has to ask: an uploader walks
     * `0..layerCount()-1` through `layer()` and is done, so `D2` (1 layer), `Cube` (6) and a future array
     * (N) need no branch anywhere — which is what keeps a kind hierarchy from costing a switch per kind.
     *
     * @return The layer count, at least 1.
     */
    int layerCount() const noexcept;

    /**
     * @brief Gets one layer's source image.
     *
     * THE numbered spelling of this texture's images: an uploader walks `0..layerCount()-1` through it and
     * is done, so `D2` (1 layer), `Cube` (6) and a future array (N) need no branch anywhere. An index
     * outside the kind is a query rather than a mistake, so it answers null instead of failing; use
     * `setLayer()` to discover an out-of-range index.
     *
     * @param index Layer index; an out-of-range index yields null.
     * @return The filling image, or null when the layer is empty or does not exist.
     */
    rptr<const imaging::Image> layer(int index) const noexcept;

  private:
    std::vector<sptr<const imaging::Image>> sources_;
    int                                              width_     = 0;
    int                                              height_    = 0;
    imaging::PixelFormat                             format_    = imaging::PixelFormat::Unknown;
    int                                              mip_count_ = 1;
    Kind                                             kind_      = Kind::D2;
    /// Allocated on the constructor's LAST line (a refused construction never leaks a slot) and released first in the
    /// destructor body; 0 bits until then.
    TextureId                                        id_{};
    /// Atomic: the backend samples it from the frame's thread (see revision()). Fills are release.
    std::atomic<std::uint64_t>                       revision_{ 0 };
};

/**
 * @brief A texture of one 2D image.
 *
 * @details
 * - The named form of `Kind::D2`; it takes no layer index at all, because a 2D texture has exactly one
 *   image and an index that can only ever be 0 is a mistake waiting to be written.
 */
class VN_GRAPHICS_API Texture2D : public Texture {
    VN_OBJECT_META_DECL;

  public:
    /**
     * @brief Describes a 2D texture, with its image left unfilled.
     *
     * @param width     Width in pixels; must be positive.
     * @param height    Height in pixels; must be positive.
     * @param format    Byte layout of one pixel; must be a format with a non-zero pixel size.
     * @param mip_count Number of mip levels including the base level; must lie in
     *                  `[1, Image::mipCapacity(width, height)]`.
     * @throws std::invalid_argument if any of the above is violated.
     */
    Texture2D(int width, int height, imaging::PixelFormat format, int mip_count = 1);

  public:
    /**
     * @brief Fills the texture with its image, or clears it.
     *
     * @param image The image filling the texture, which must match the description, or null to clear it.
     * @throws std::invalid_argument if @p image does not match the description.
     */
    void setImage(sptr<const imaging::Image> image);

    /**
     * @brief Gets the image filling the texture.
     *
     * @return The image, or null while the texture is still empty.
     */
    rptr<const imaging::Image> image() const noexcept;
};

/**
 * @brief A texture of six 2D images forming a cube, one per face.
 *
 * @details
 * - The faces are NAMED rather than numbered, because the numbering is not a free choice: Vulkan fixes
 *   the layer order to +X, -X, +Y, -Y, +Z, -Z, so a caller passing "4" would have to know that order to
 *   fill the face it meant.
 * - The faces are square by construction: a cube map with non-square faces is a description no sampling
 *   hardware accepts, so the size is stated once rather than width and height being two chances to
 *   disagree.
 */
class VN_GRAPHICS_API CubeMap : public Texture {
    VN_OBJECT_META_DECL;

  public:
    /** @brief One face of the cube, in Vulkan's layer order. */
    enum class Face : std::uint8_t
    {
        PosX, // Layer 0, +X.
        NegX, // Layer 1, -X.
        PosY, // Layer 2, +Y.
        NegY, // Layer 3, -Y.
        PosZ, // Layer 4, +Z.
        NegZ, // Layer 5, -Z.
    };

  public:
    /**
     * @brief Describes a cube map, with every face left unfilled.
     *
     * @param size      Width AND height in pixels of every face; must be positive.
     * @param format    Byte layout of one pixel; must be a format with a non-zero pixel size.
     * @param mip_count Number of mip levels including the base level; must lie in
     *                  `[1, Image::mipCapacity(size, size)]`.
     * @throws std::invalid_argument if any of the above is violated.
     */
    CubeMap(int size, imaging::PixelFormat format, int mip_count = 1);

  public:
    /**
     * @brief Gets a stable, human-readable name for a face, for diagnostics.
     *
     * @param face Face to name.
     * @return The face's name, or `"Unknown"` for an out-of-range value.
     */
    static const char* faceName(Face face) noexcept;

    /**
     * @brief Fills one face, or clears it.
     *
     * @param face  Face to fill.
     * @param image The image filling the face, which must match the description, or null to clear it.
     * @throws std::invalid_argument if @p image does not match the description.
     */
    void setFaceImage(Face face, sptr<const imaging::Image> image);

    /**
     * @brief Gets one face's image.
     *
     * @param face Face to query.
     * @return The image filling that face, or null while it is still empty.
     */
    rptr<const imaging::Image> faceImage(Face face) const noexcept;
};

VN_GRAPHICS_NS_END
