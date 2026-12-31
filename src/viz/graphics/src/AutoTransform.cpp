#include <vine/graphics/AutoTransform.hpp>

#include <algorithm>
#include <cmath>

#include <vine/graphics/View.hpp>
#include <vine/math/Transform3.hpp>

VN_GRAPHICS_NS_BEGIN

namespace
{

/// OSG's reference radius for screen-space scaling: a local radius of 0.48 covers one pixel.
constexpr double kAutoScaleReferenceRadius = 0.48;

/**
 * @brief Builds a rotation matrix whose columns are the given local axes in world space.
 *
 * @param x Local +X in world space.
 * @param y Local +Y in world space.
 * @param z Local +Z in world space.
 * @return The rotation matrix (translation zero, bottom-right one).
 */
Mat4d rotationFromBasis(const Vec3d& x, const Vec3d& y, const Vec3d& z)
{
    Mat4d rotation;
    rotation.element(0, 0) = x.x;
    rotation.element(0, 1) = y.x;
    rotation.element(0, 2) = z.x;
    rotation.element(1, 0) = x.y;
    rotation.element(1, 1) = y.y;
    rotation.element(1, 2) = z.y;
    rotation.element(2, 0) = x.z;
    rotation.element(2, 1) = y.z;
    rotation.element(2, 2) = z.z;
    return rotation;
}

/**
 * @brief Returns the local rotation that cancels the model-view rotation (a screen-aligned billboard).
 *
 * @details
 * - The input is the node's model-view (view * parent world), so the parent's rotation/scale are part of
 *   the rotation being cancelled - exactly OSG's `computeMatrix` (decompose the model-view, invert its
 *   rotation). A non-uniform parent scale can leave a shear; the decomposition then falls back to the
 *   rigid transpose.
 *
 * @param model_view The node's world-to-view matrix (view * parent world).
 * @return The local rotation whose world result is screen-aligned.
 */
Mat4d screenRotation(const Mat4d& model_view)
{
    Vec3d translation;
    Quatd rotation;
    Vec3d scale;
    if (vn::math::decompose(model_view, translation, rotation, scale)) {
        return vn::math::rotate(rotation.inverted());
    }
    // Fall back to the rigid case: the inverse of an orthonormal rotation is its transpose.
    Mat4d result;
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            result.element(row, col) = model_view.element(col, row);
        }
    }
    return result;
}

/**
 * @brief Returns the pure turn around @p axis that points @p normal at @p local_eye as much as the axis allows.
 *
 * @details
 * - The eye vector is projected onto the plane perpendicular to @p axis; the angle is measured from the
 *   normal's perpendicular projection to that vector. If the eye lies ON the axis there is no preferred
 *   direction, so the result is the identity (a cylindrical billboard cannot choose a side).
 *
 * @param local_eye Eye point in the node's local frame.
 * @param position  The node's local position.
 * @param axis      Normalized rotation axis.
 * @param normal    Normalized front direction, perpendicular to @p axis.
 * @return The rotation matrix around @p axis.
 */
Mat4d axisRotation(const Vec3d& local_eye, const Point3d& position, const Vec3d& axis, const Vec3d& normal)
{
    const Vec3d to_eye = local_eye - Vec3d(position.x, position.y, position.z);
    const Vec3d flat   = to_eye - axis * to_eye.dot(axis);
    if (flat.length2() <= 0.0) {
        return Mat4d();
    }
    const Vec3d  side  = axis.cross(normal).normalized();
    const double angle = std::atan2(flat.dot(side), flat.dot(normal));
    return vn::math::rotate(axis, angle);
}

/**
 * @brief Returns a rotation whose local +Z points from @p world_position at @p eye.
 *
 * @param world_position The billboard's world position.
 * @param eye            The camera's eye point.
 * @param up             The camera's up direction (keeps the billboard from rolling).
 * @return The world-space billboard rotation.
 */
Mat4d cameraRotation(const Point3d& world_position, const Vec3d& eye, const Vec3d& up)
{
    Vec3d to_eye = eye - Vec3d(world_position.x, world_position.y, world_position.z);
    if (to_eye.length2() <= 0.0) {
        // The eye sits ON the billboard: any orientation is as good as another. Use the camera's up as the
        // normal so the result stays finite instead of normalizing a zero vector.
        to_eye = up;
    }
    const Vec3d z = to_eye.normalized();
    Vec3d       x = up.cross(z);
    if (x.length2() <= 0.0) {
        // Looking straight along the up axis: choose a stable perpendicular instead of rolling arbitrarily.
        x = Vec3d(0.0, 1.0, 0.0).cross(z);
        if (x.length2() <= 0.0) {
            x = Vec3d(1.0, 0.0, 0.0).cross(z);
        }
    }
    x             = x.normalized();
    const Vec3d y = z.cross(x);
    return rotationFromBasis(x, y, z);
}

/**
 * @brief OSG's pixel size for one local unit, as a SCALE (the reciprocal), clamped by the node's limits.
 *
 * @details
 * - One function, used by the placement value only: the node no longer resolves a view itself (see
 *   AutoTransform::viewPlacement), so the math lives next to the value that carries it.
 *
 * @param position      The billboard's position in its own frame.
 * @param authored      The authored scale (the answer when no viewport is stated).
 * @param minimum_scale Lower clamp.
 * @param maximum_scale Upper clamp.
 * @param view          The view being drawn.
 * @param parent_world  The placement the node inherits (part of the model-view).
 * @return The uniform scale to draw with.
 */
double screenScaleFor(const Point3d& position,
                      const Vec3d&   authored,
                      double         minimum_scale,
                      double         maximum_scale,
                      const View& view,
                      const Mat4d&   parent_world)
{
    // OSG's pixelSize(position, 0.48): 0.48 local units at the node cover N pixels, and the scale that keeps
    // that constant is 1/N. The model-view includes the parent, so a parent scale is cancelled by the local
    // scale (a non-uniform parent scale is an approximation; document it).
    if (!view.hasViewport()) {
        return authored.x;
    }
    // Project one local unit along X and Y at the node's position. The model-view includes the parent, so a
    // parent scale/rotation (and a perspective depth) is part of the measured pixel size. This is the same
    // quantity OSG's computePixelSizeVector measures, without assuming the parent is rigid.
    const Mat4d   view_projection = view.camera.projection * (view.camera.view * parent_world);
    const Point3d origin          = view_projection * position;
    const Point3d x_axis          = view_projection * Point3d(position.x + 1.0, position.y, position.z);
    const Point3d y_axis          = view_projection * Point3d(position.x, position.y + 1.0, position.z);

    const double half_width   = static_cast<double>(view.viewport.width) * 0.5;
    const double half_height  = static_cast<double>(view.viewport.height) * 0.5;
    const auto   pixel_length = [&](const Point3d& point) {
        const double dx = (point.x - origin.x) * half_width;
        const double dy = (point.y - origin.y) * half_height;
        return std::sqrt(dx * dx + dy * dy);
    };
    // Use the tighter axis so a non-square viewport keeps the whole billboard inside the picture.
    const double pixels_per_local = std::min(pixel_length(x_axis), pixel_length(y_axis));
    const double pixel_size       = kAutoScaleReferenceRadius * pixels_per_local;
    if (!(pixel_size > 0.0) || !std::isfinite(pixel_size)) {
        return authored.x;
    }
    const double scale = 1.0 / pixel_size;
    if (!std::isfinite(scale)) {
        return authored.x;
    }
    return std::clamp(scale, minimum_scale, maximum_scale);
}

/**
 * @brief An AutoTransform's per-view placement as a value: the switches and numbers, and the math they imply.
 *
 * @details
 * - The node builds one per build (see AutoTransform::viewPlacement) and a draw-list row carries it, so the select
 *   resolves a billboard from the view exactly like any other row - no node, no camera object.
 * - The three answers are the node's old three hooks, unchanged in meaning: the declared (widest) dependence, the
 *   per-view dependence together with the local matrix, and a box that covers every orientation.
 */
class AutoTransformPlacement final : public ViewPlacement {
  public:
    AutoTransformPlacement(AutoTransform::AutoRotateMode mode,
                           bool                           auto_scale,
                           Point3d                        position,
                           Quatd                          rotation,
                           Vec3d                          scale,
                           Point3d                        pivot,
                           Vec3d                          axis,
                           Vec3d                          normal,
                           double                         minimum_scale,
                           double                         maximum_scale)
      : mode_(mode)
      , auto_scale_(auto_scale)
      , position_(position)
      , rotation_(rotation)
      , scale_(scale)
      , pivot_(pivot)
      , axis_(axis)
      , normal_(normal)
      , minimum_scale_(minimum_scale)
      , maximum_scale_(maximum_scale)
    {}

    ViewDependence declaredDependence() const noexcept override
    {
        if (auto_scale_) {
            // Conservative: a view without a viewport resolves like None, but a bake has no view to ask.
            return ViewDependence::ViewAndViewport;
        }
        return mode_ != AutoTransform::AutoRotateMode::NoRotation ? ViewDependence::View : ViewDependence::None;
    }

    ViewDependence dependence(const View& view) const noexcept override
    {
        const bool auto_rotate = mode_ != AutoTransform::AutoRotateMode::NoRotation;
        const bool auto_scale  = auto_scale_ && view.hasViewport();
        if (!auto_rotate && !auto_scale) {
            return ViewDependence::None;
        }
        return auto_scale ? ViewDependence::ViewAndViewport : ViewDependence::View;
    }

    Mat4d localMatrix(const Mat4d& parent_world, const View& view) const override
    {
        // The automatic rotation is computed in THIS node's frame, exactly as OSG does: the model-view includes
        // the parent transform, so a parent rotation is cancelled by the local rotation and a parent scale is
        // inherited. RotateToCamera needs the eye/up expressed in the same local frame.
        Mat4d auto_rotation;
        if (mode_ != AutoTransform::AutoRotateMode::NoRotation) {
            if (mode_ == AutoTransform::AutoRotateMode::RotateToScreen) {
                auto_rotation = screenRotation(view.camera.view * parent_world);
            }
            else {
                Mat4d         parent_inverse = parent_world;
                const bool    inverted       = parent_inverse.invert();
                const Point3d local_point    = inverted ? parent_inverse * Point3d(view.camera.eye.x, view.camera.eye.y, view.camera.eye.z) : Point3d(view.camera.eye.x, view.camera.eye.y, view.camera.eye.z);
                const Vec3d   local_eye(local_point.x, local_point.y, local_point.z);
                if (mode_ == AutoTransform::AutoRotateMode::RotateToCamera) {
                    const Vec3d local_up = inverted ? parent_inverse * view.camera.up : view.camera.up;
                    auto_rotation        = cameraRotation(position_, local_eye, local_up);
                }
                else {
                    auto_rotation = axisRotation(local_eye, position_, axis_, normal_);
                }
            }
        }

        Vec3d draw_scale = scale_;
        if (auto_scale_ && view.hasViewport()) {
            const double scale = screenScaleFor(position_, scale_, minimum_scale_, maximum_scale_, view, parent_world);
            draw_scale         = Vec3d(scale, scale, scale);
        }

        // The local matrix is the ordinary T * R * S * T(-pivot); the walk multiplies the parent on the left,
        // so parent translation, rotation and scale all reach the billboard (OSG semantics).
        return vn::math::translate(Vec3d(position_.x, position_.y, position_.z)) * auto_rotation * vn::math::rotate(rotation_) *
               vn::math::scale(draw_scale) * vn::math::translate(Vec3d(-pivot_.x, -pivot_.y, -pivot_.z));
    }

    Aabbd conservativeParentBox(const Aabbd& own_box) const override
    {
        if (!own_box.isValid()) {
            return own_box;
        }
        // The automatic rotation turns about `position_`, so a cube around it covers every orientation. `position_`
        // and the authored placement are stated in the PARENT frame (they are what `matrix_` composes), which is the
        // frame this answer has to be in. The scale that may be applied is the authored one, or the finite maximum
        // when screen scaling is on (a view can make the node bigger than either, which is what isBounded() reports).
        Vec3d bound_scale = scale_;
        if (auto_scale_ && maximum_scale_ < std::numeric_limits<double>::max()) {
            bound_scale = Vec3d(maximum_scale_, maximum_scale_, maximum_scale_);
        }
        const Aabbd placed = own_box.transformed(vn::math::translate(Vec3d(position_.x, position_.y, position_.z)) * vn::math::rotate(rotation_) *
                                                 vn::math::scale(bound_scale) * vn::math::translate(Vec3d(-pivot_.x, -pivot_.y, -pivot_.z)));
        const auto  mn     = placed.min();
        const auto  mx     = placed.max();
        double      radius = 0.0;
        const double xs[2] = { mn.x, mx.x };
        const double ys[2] = { mn.y, mx.y };
        const double zs[2] = { mn.z, mx.z };
        for (const double x : xs) {
            for (const double y : ys) {
                for (const double z : zs) {
                    radius = std::max(radius, (Vec3d(x - position_.x, y - position_.y, z - position_.z)).length());
                }
            }
        }
        Aabbd box = Aabbd::empty();
        box.expandBy(Point3d(position_.x - radius, position_.y - radius, position_.z - radius));
        box.expandBy(Point3d(position_.x + radius, position_.y + radius, position_.z + radius));
        return box;
    }

    bool isBounded() const noexcept override
    {
        // Screen scaling has no view-independent size when no finite maximum was stated (see maximumScale).
        return !auto_scale_ || maximum_scale_ < std::numeric_limits<double>::max();
    }

  private:
    AutoTransform::AutoRotateMode mode_{ AutoTransform::AutoRotateMode::NoRotation };
    bool                          auto_scale_{ false };
    Point3d                       position_{};
    Quatd                         rotation_{};
    Vec3d                         scale_{ 1.0, 1.0, 1.0 };
    Point3d                       pivot_{};
    Vec3d                         axis_{ 0.0, 0.0, 1.0 };
    Vec3d                         normal_{ 0.0, -1.0, 0.0 };
    double                        minimum_scale_{ 0.0 };
    double                        maximum_scale_{ std::numeric_limits<double>::max() };
};

} // namespace

VN_OBJECT_META_IMPL(AutoTransform, Group);

AutoTransform::AutoTransform() = default;

AutoTransform::~AutoTransform() = default;

Point3d AutoTransform::position() const
{
    return position_;
}

void AutoTransform::setPosition(const Point3d& position)
{
    if (position_ == position) {
        return;
    }
    position_ = position;
    recompose();
}

Quatd AutoTransform::rotation() const
{
    return rotation_;
}

void AutoTransform::setRotation(const Quatd& rotation)
{
    if (rotation_ == rotation) {
        return;
    }
    rotation_ = rotation;
    recompose();
}

Vec3d AutoTransform::scale() const
{
    return scale_;
}

void AutoTransform::setScale(const Vec3d& scale)
{
    if (scale_ == scale) {
        return;
    }
    scale_ = scale;
    recompose();
}

Point3d AutoTransform::pivot() const
{
    return pivot_;
}

void AutoTransform::setPivot(const Point3d& pivot)
{
    if (pivot_ == pivot) {
        return;
    }
    pivot_ = pivot;
    recompose();
}

AutoTransform::AutoRotateMode AutoTransform::autoRotateMode() const
{
    return mode_;
}

void AutoTransform::setAutoRotateMode(AutoRotateMode mode)
{
    if (mode_ == mode) {
        return;
    }
    mode_ = mode;
    recompose();
}

Vec3d AutoTransform::axis() const
{
    return axis_;
}

void AutoTransform::setAxis(const Vec3d& axis)
{
    if (!(axis.length2() > 0.0)) {
        return;
    }
    const Vec3d normalized = axis.normalized();
    if (normalized == axis_) {
        return;
    }
    axis_        = normalized;
    // The front direction must stay in the plane perpendicular to the axis; re-project it.
    Vec3d normal = normal_ - axis_ * normal_.dot(axis_);
    if (!(normal.length2() > 0.0)) {
        // The old normal was parallel to the new axis: choose a stable perpendicular. Z is avoided when
        // the axis is already close to Z, so the fallback never collapses.
        normal = (std::abs(axis_.z) < 0.9 ? Vec3d(0.0, 0.0, 1.0) : Vec3d(1.0, 0.0, 0.0)).cross(axis_);
    }
    normal_ = normal.normalized();
    recompose();
}

Vec3d AutoTransform::normal() const
{
    return normal_;
}

void AutoTransform::setNormal(const Vec3d& normal)
{
    const Vec3d flat = normal - axis_ * normal.dot(axis_);
    if (!(flat.length2() > 0.0)) {
        return; // zero or parallel to the axis: no in-plane direction to turn toward
    }
    const Vec3d normalized = flat.normalized();
    if (normalized == normal_) {
        return;
    }
    normal_ = normalized;
    recompose();
}

bool AutoTransform::autoScaleToScreen() const
{
    return auto_scale_to_screen_;
}

void AutoTransform::setAutoScaleToScreen(bool enabled)
{
    if (auto_scale_to_screen_ == enabled) {
        return;
    }
    auto_scale_to_screen_ = enabled;
    // The view-independent matrix is unchanged, but the per-view one and the conservative bound are not - recompose()
    // is what keeps the cached placement's identity tied to the facts it carries (see viewPlacement).
    recompose();
}

double AutoTransform::minimumScale() const
{
    return minimum_scale_;
}

void AutoTransform::setMinimumScale(double scale)
{
    const double minimum = std::max(0.0, scale);
    const double maximum = std::max(maximum_scale_, minimum);
    if (minimum == minimum_scale_ && maximum == maximum_scale_) {
        return;
    }
    minimum_scale_ = minimum;
    maximum_scale_ = maximum;
    recompose();
}

double AutoTransform::maximumScale() const
{
    return maximum_scale_;
}

void AutoTransform::setMaximumScale(double scale)
{
    const double maximum = std::max(0.0, scale);
    const double minimum = std::min(minimum_scale_, maximum);
    if (minimum == minimum_scale_ && maximum == maximum_scale_) {
        return;
    }
    minimum_scale_ = minimum;
    maximum_scale_ = maximum;
    recompose();
}

Mat4d AutoTransform::matrix() const
{
    return matrix_;
}

Mat4d AutoTransform::localTransformMatrix() const
{
    return matrix_;
}

sptr<const ViewPlacement> AutoTransform::viewPlacement() const
{
    // THE CACHED VALUE, REBUILT BY recompose(): every mutator of a fact this value carries goes through
    // recompose, so an unchanged node answers the SAME object every call - the identity a publication compares to know
    // nothing moved (`RowOwn::Fold`) - and a changed node answers a fresh value holding the new facts. Building one per
    // call made every bake look like a new placement, which is what made the placement lie outside the share test's
    // reach (its equality saw only the fold's answer, and two placements can fold to the same answer).
    return placement_;
}

Aabbd AutoTransform::boundingBox() const
{
    // An automatic billboard can point in any direction; a sphere around position covers every orientation.
    // The subtree box is already in this node's own frame (pivot and scale included), so its farthest corner
    // is the radius to use.
    const std::optional<Aabbd> local = subtreeBounds();
    if (!local.has_value() || !local->isValid()) {
        return Group::boundingBox();
    }

    // The actual screen scale is not known without a camera; a finite maximum is the conservative choice.
    Vec3d bound_scale = scale_;
    if (auto_scale_to_screen_ && maximum_scale_ < std::numeric_limits<double>::max()) {
        bound_scale = Vec3d(maximum_scale_, maximum_scale_, maximum_scale_);
    }

    const Mat4d  parent_world = parent() != nullptr ? parent()->worldMatrix() : Mat4d();
    const auto   mn           = local->min();
    const auto   mx           = local->max();
    double       radius       = 0.0;
    const double xs[2]        = { mn.x, mx.x };
    const double ys[2]        = { mn.y, mx.y };
    const double zs[2]        = { mn.z, mx.z };
    for (const double x : xs) {
        for (const double y : ys) {
            for (const double z : zs) {
                // The node's own transform is T(position) * R * S * T(-pivot): measure from the pivot and
                // apply the scale before asking for a length, or a scaled billboard would under-report.
                // The parent's linear part is then applied so its scale/shear is covered too.
                const Vec3d offset((x - pivot_.x) * bound_scale.x, (y - pivot_.y) * bound_scale.y, (z - pivot_.z) * bound_scale.z);
                radius = std::max(radius, (parent_world * offset).length());
            }
        }
    }

    const Point3d world_position = parent_world * position_;
    Aabbd         box            = Aabbd::empty();
    box.expandBy(Point3d(world_position.x - radius, world_position.y - radius, world_position.z - radius));
    box.expandBy(Point3d(world_position.x + radius, world_position.y + radius, world_position.z + radius));
    return box;
}

void AutoTransform::recompose()
{
    matrix_ = vn::math::translate(Vec3d(position_.x, position_.y, position_.z)) * vn::math::rotate(rotation_) * vn::math::scale(scale_) *
              vn::math::translate(Vec3d(-pivot_.x, -pivot_.y, -pivot_.z));
    // THE PER-VIEW PLACEMENT IS PART OF THE NODE'S OWN FACTS: rebuilt here so its identity moves exactly when one of
    // the numbers it carries does (see viewPlacement). NoRotation without auto-scale has no per-view placement at all.
    if (mode_ == AutoRotateMode::NoRotation && !auto_scale_to_screen_) {
        placement_.reset();
    }
    else {
        placement_ = vn::make_shared<AutoTransformPlacement>(mode_,
                                                              auto_scale_to_screen_,
                                                              position_,
                                                              rotation_,
                                                              scale_,
                                                              pivot_,
                                                              axis_,
                                                              normal_,
                                                              minimum_scale_,
                                                              maximum_scale_);
    }
    // The placement changed: every derived scene row above is stale and every collected command would say a different
    // matrix (see Node::announceContentChange).
    announceContentChange();
}

VN_GRAPHICS_NS_END
