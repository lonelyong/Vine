#pragma once

#include <vine/models/models_global.hpp>

#include <cstdint>
#include <stdexcept>

#include <vine/INameable.hpp>
#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/math/Math.hpp>

VN_MODELS_NS_BEGIN

/**
 * @brief Coarse shape family used for category-level dispatch.
 *
 * @details
 * - A family is a branch of the class tree: every `Box` is a `Primitive`, every `TriangleMesh` is a `Mesh`, and
 *   `BrepShape` and `PointCloud` are families of one type each.
 * - `shapeType()` answers the concrete class and `shapeFamily()` the branch it belongs to; the second is derived
 *   from the first, so the two can never disagree.
 */
enum class ShapeFamily
{
    /// Not a concrete shape yet.
    Unknown = 0,
    /// Parametric primitive (Primitive).
    Primitive,
    /// Polygonal mesh (Mesh).
    Mesh,
    /// Boundary-representation solid (BrepShape).
    Brep,
    /// Unconnected points (PointCloud).
    PointCloud,
};

/**
 * @brief Concrete shape type used for fine-grained dispatch.
 *
 * @details
 * - Every value spells the class it names (`Box`, `TriangleMesh`, `BrepShape`, …), so a tag and a class are read
 *   as one word.
 * - The value is stated once, by the class's own constructor, and nothing restates it afterwards.
 */
enum class ShapeType
{
    /// Not a concrete shape yet.
    Unknown = 0,
    /// Axis-aligned box (Box).
    Box,
    /// Cylinder (Cylinder).
    Cylinder,
    /// Cone (Cone).
    Cone,
    /// Sphere (Sphere).
    Sphere,
    /// Ellipsoid (Ellipsoid).
    Ellipsoid,
    /// Triangle mesh; whether it is indexed depends on whether it has indices.
    TriangleMesh,
    /// Quad mesh; each face has four corners.
    QuadMesh,
    /// Mixed polygon mesh; face offsets delimit faces of three or more corners.
    MixedMesh,
    /// Line/segment mesh; vertex pairs form independent line segments.
    LineMesh,
    /// Boundary-representation solid (BrepShape).
    BrepShape,
    /// Unconnected points (PointCloud).
    PointCloud,
};

/**
 * @brief Base class for every modelling shape: one type, one name, one revision.
 *
 * @details
 * - A shape states its concrete type once, when it is constructed, and never restates it: `shapeType()` is the
 *   class's own name in `ShapeType` and `shapeFamily()` is the branch of the tree it sits in.
 * - Every shape carries a name: a loader fills it from the source model, so a shape that came out of a file can be
 *   told apart from its siblings. The name is free-form and may be empty; a name is diagnostics, not content, so
 *   setName() does not move the revision.
 * - The revision belongs to the shape's editable value: every accepted value setter bumps it once when the stored
 *   value changes, and a setter that states the same value is a no-op. `BrepShape` is the one exception: it holds an
 *   immutable backend revision whose number is propagated from the owning body, so its setShape() reports nothing and
 *   the producer states the revision with setRevision() (see `brep::Body`).
 * - `setRevision()` / `bumpRevision()` remain the escape hatch for an out-of-band report (for example a value built
 *   from an external source version); they are not the ordinary edit path.
 */
class VN_MODELS_API Shape : public vn::Object, public vn::INameable {
    VN_OBJECT_META_DECL;

  protected:
    /**
     * @brief Constructs a shape that reports @p type.
     *
     * @details
     * - The type is written here and nowhere else, and every subclass passes its own and nothing else, so
     *   `shapeType()` cannot name a class other than the one that was constructed.
     * - Protected so Shape itself cannot be instantiated: a shape is always one of the concrete classes.
     *
     * @param type The concrete tag; a subclass states its own.
     */
    explicit Shape(ShapeType type) noexcept;

  public:
    /// Tolerance below which a characteristic size does not count as a volume; the float epsilon, because every
    /// dimension a shape stores is a float.
    static constexpr double kVolumeEpsilon = static_cast<double>(vn::math::EPS<float>());

    /**
     * @brief Returns the shape name.
     *
     * @return The name; empty when the shape was never named.
     */
    const String& name() const noexcept override
    {
        return name_;
    }

    /**
     * @brief Sets the shape name.
     *
     * @note
     * - A name is diagnostics, not content: this does not move revision().
     *
     * @param name The new name; may be empty.
     */
    void setName(const String& name) override
    {
        name_ = name;
    }

    /**
     * @brief Returns whether this shape's state can be queried.
     *
     * @details
     * - Every shape answers from its own state: a primitive from its dimensions, a mesh from its channels, a B-rep
     *   from the handle it holds, a point cloud from its point count. The base cannot answer for them, so there is
     *   no default.
     *
     * @return true when the shape holds geometry its queries can use.
     */
    virtual bool isValid() const = 0;

    /**
     * @brief Returns whether the shape reports the volume it encloses.
     *
     * @details
     * - Only a shape that can measure answers true: a parametric primitive forwards to its analytic solid, while a
     *   mesh, a B-rep and a point cloud answer false because none of them tracks its closure here.
     * - The tolerance has one home, `kVolumeEpsilon`. Every declaration restates it as its default because C++
     *   neither inherits a default argument nor resolves one by anything but the static type of the call; restating
     *   the constant (never a second number) is what keeps `box.hasVolume()` and `Shape& s = box; s.hasVolume()` from
     *   answering differently.
     *
     * @param eps Numerical tolerance a characteristic size must exceed for the volume to count.
     * @return true when the shape encloses a volume by that measure; false when it reports none at all.
     */
    virtual bool hasVolume(double eps = kVolumeEpsilon) const;

    /**
     * @brief Returns the concrete shape type.
     *
     * @return The ShapeType of this shape.
     */
    ShapeType shapeType() const
    {
        return shape_type_;
    }

    /**
     * @brief Returns the coarse family this shape belongs to.
     *
     * @details
     * - The family is derived from the stored type, so it can never be inconsistent with it: one switch in
     *   `Shape.cpp` maps every type to its branch, and a type the switch does not name is a compile error.
     *
     * @return The ShapeFamily of this shape.
     */
    ShapeFamily shapeFamily() const;

    /**
     * @brief Returns the content revision of this shape.
     *
     * @details
     * - Accepted value setters bump it themselves once per real change; a no-op assignment leaves it alone. A name is
     *   diagnostics, not content, so setName() never moves it. Bytes a shape shares live in their buffers and are
     *   announced on `Buffer::revision()` instead.
     * - It is the counterpart of Buffer::revision() (one byte stream) and Geometry::revision() (one draw's layout):
     *   the shape's own value, reported by whoever changes it.
     * - `BrepShape` is the exception: its revision identifies an immutable backend body revision and is reported by the
     *   producer through setRevision(), never by setShape().
     *
     * @return Monotonic counter (starts at 0).
     */
    std::uint64_t revision() const noexcept
    {
        return revision_;
    }

    /**
     * @brief Reports a content revision; the revision only moves forward.
     *
     * @details
     * - Reporting the current value is a no-op. A lower value is refused instead of making a consumer treat old
     *   content as current. Prefer bumpRevision() when the next revision number is not already known.
     *
     * @param revision Revision to report; must not be lower than revision().
     * @throws std::invalid_argument when @p revision would move the revision backwards.
     */
    void setRevision(std::uint64_t revision)
    {
        if (revision < revision_) {
            throw std::invalid_argument("Shape::setRevision: the revision must not move backwards");
        }
        revision_ = revision;
    }

    /**
     * @brief Advances the content revision by one (the explicit out-of-band report).
     */
    void bumpRevision() noexcept
    {
        ++revision_;
    }

  private:
    /// Name of the shape; empty when unnamed.
    String name_;

    /// Concrete shape type; written once, by the constructor.
    ShapeType shape_type_;

    /// Content revision; advanced by an accepted value setter, setRevision() or bumpRevision().
    std::uint64_t revision_ = 0;
};

VN_MODELS_NS_END