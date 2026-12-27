/**
 * @brief `vn::Object` is the metatype base, so only a graphics type whose runtime type is queried (or that
 *        travels as `Object*`) derives it (`graphics-architecture.md` 2.24, ADR-2026-12-19-what-derives-object).
 *
 * The rule is a type fact, so the assertions are `static_assert`s: a type that gains or loses the base stops
 * compiling here, next to the sentence saying whether the rule or the type's consumer has to change.
 */

#include <gtest/gtest.h>

#include <type_traits>

#include <vine/Object.hpp>

#include <vine/graphics/AxisGizmo.hpp>
#include <vine/graphics/Camera.hpp>
#include <vine/graphics/FpsOverlay.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/ImageRef.hpp>
#include <vine/graphics/Light.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/PassChain.hpp>
#include <vine/graphics/RenderBackend.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/RenderPass.hpp>
#include <vine/graphics/RenderTarget.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/ShaderProgram.hpp>
#include <vine/graphics/StateNode.hpp>
#include <vine/graphics/Texture.hpp>
#include <vine/graphics/ViewCube.hpp>

namespace
{

template <typename T>
concept ObjectDerived = std::is_base_of_v<vn::Object, T>;

// THE TYPES WHOSE RUNTIME TYPE IS QUERIED OR THAT TRAVEL AS Object* (graphics-architecture.md 2.24):
// the Node family (obj_cast in the scene walk), Texture / ShaderProgram (releaseContent's obj_cast), the overlays
// (PassChain's Object* content and its obj_cast), and Scene (reached by dynamic_cast from detail::Backdrop).
static_assert(ObjectDerived<vn::graphics::Node>);
static_assert(ObjectDerived<vn::graphics::Group>);
static_assert(ObjectDerived<vn::graphics::StateNode>);
static_assert(ObjectDerived<vn::graphics::Geometry>);
static_assert(ObjectDerived<vn::graphics::Texture>);
static_assert(ObjectDerived<vn::graphics::Texture2D>);
static_assert(ObjectDerived<vn::graphics::ShaderProgram>);
static_assert(ObjectDerived<vn::graphics::AxisGizmo>);
static_assert(ObjectDerived<vn::graphics::FpsOverlay>);
static_assert(ObjectDerived<vn::graphics::ViewCube>);
static_assert(ObjectDerived<vn::graphics::Scene>);

// THE CLOSED TYPES WITH NO DISPATCH SITE AND NO Object* CHANNEL: a plain class is enough, and deriving Object
// would claim a runtime type nothing asks about.
static_assert(!ObjectDerived<vn::graphics::Camera>);
static_assert(!ObjectDerived<vn::graphics::Light>);
static_assert(!ObjectDerived<vn::graphics::Material>);
static_assert(!ObjectDerived<vn::graphics::MaterialInstance>);
static_assert(!ObjectDerived<vn::graphics::RenderPass>);
static_assert(!ObjectDerived<vn::graphics::RenderTarget>);
static_assert(!ObjectDerived<vn::graphics::RenderEngine>);
static_assert(!ObjectDerived<vn::graphics::PassChain>);
static_assert(!ObjectDerived<vn::graphics::ImageRef>);
static_assert(!ObjectDerived<vn::graphics::RenderBackend>);

} // namespace

TEST(ObjectFamilyTest, TheKeptMetatypeChainStillAnswersTheDispatch)
{
    const auto group = vn::make_shared<vn::graphics::Group>();
    EXPECT_EQ(vn::obj_cast<vn::graphics::Node>(group.get()), static_cast<vn::graphics::Node*>(group.get()));
    EXPECT_EQ(vn::obj_cast<vn::graphics::StateNode>(group.get()), nullptr);
}
