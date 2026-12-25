#include <vine/models/Shape.hpp>

VN_MODELS_NS_BEGIN

VN_OBJECT_META_IMPL(Shape, vn::Object, vn::INameable)

Shape::Shape(ShapeType type) noexcept
  : shape_type_(type)
{}

bool Shape::hasVolume(double eps) const
{
    // A shape that can measure answers this itself. The base has no dimensions to test, so the answer is "no volume
    // reported" rather than a guess from the tag: the tag says which class this is, never what that class can answer.
    (void)eps;
    return false;
}

ShapeFamily Shape::shapeFamily() const
{
    switch (shape_type_) {
    case ShapeType::Unknown: return ShapeFamily::Unknown;
    case ShapeType::Box:
    case ShapeType::Cylinder:
    case ShapeType::Cone:
    case ShapeType::Sphere:
    case ShapeType::Ellipsoid: return ShapeFamily::Primitive;
    case ShapeType::TriangleMesh:
    case ShapeType::QuadMesh:
    case ShapeType::MixedMesh:
    case ShapeType::LineMesh: return ShapeFamily::Mesh;
    case ShapeType::BrepShape: return ShapeFamily::Brep;
    case ShapeType::PointCloud: return ShapeFamily::PointCloud;
    }
    return ShapeFamily::Unknown;
}

VN_MODELS_NS_END