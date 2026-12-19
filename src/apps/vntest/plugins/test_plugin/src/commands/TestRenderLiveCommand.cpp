#include "TestRenderLiveCommand.hpp"

#include <QCoreApplication>
#include <QTimer>

#include <cmath>

#include <vine/Colorf.hpp>
#include <vine/appfw/gui/CommandTarget.hpp>
#include <vine/appfw/gui/View3D.hpp>
#include <vine/appfw/gui/Viewer.hpp>
#include <vine/models/Array.hpp>
#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/Group.hpp>
#include <vine/graphics/Material.hpp>
#include <vine/graphics/MatrixTransform.hpp>
#include <vine/graphics/Node.hpp>
#include <vine/graphics/RenderEngine.hpp>
#include <vine/graphics/Scene.hpp>
#include <vine/graphics/SceneView.hpp>
#include <vine/math/Transform3.hpp>

namespace vn::test_plugin
{

namespace
{

using vn::sptr;
using vn::math::Vec3d;
using vn::math::Vec3f;

/**
 * @brief Adds a unit triangle at a world-space position to the scene.
 *
 * Attaches the triangle under the scene's root group, creating an identity
 * root Group on the scene when none is set yet.
 *
 * @param scene   Target scene.
 * @param diffuse Diffuse colour of the triangle.
 * @param name    Name of the node and geometry.
 * @param at      World-space position.
 * @return The created node (kept alive by the scene).
 */
sptr<vn::graphics::MatrixTransform> addDemoTriangle(vn::graphics::Scene* scene, const vn::Colorf& diffuse, const vn::String& name, const Vec3d& at)
{
    // One triangle in the XY plane, authored directly as positions.
    const vn::models::Vec3fArray positions = { Vec3f(-1.0f, -1.0f, 0.0f), Vec3f(1.0f, -1.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f) };

    auto geometry = vn::make_shared<vn::graphics::Geometry>();
    geometry->setName(name);
    geometry->setPositions(vn::graphics::packAttribute(positions));

    auto material = vn::make_shared<vn::graphics::Material>();
    material->setBaseColor(diffuse);
    geometry->setMaterial(material);

    auto node = vn::make_shared<vn::graphics::MatrixTransform>();
    node->setName(name);
    node->setMatrix(vn::math::translate(at));
    node->addChild(geometry);

    vn::graphics::Group* root = dynamic_cast<vn::graphics::Group*>(scene->root().get());
    if (root == nullptr) {
        auto group = vn::make_shared<vn::graphics::Group>();
        scene->setRoot(group);
        root = group.get();
    }
    root->addChild(node);
    return node;
}

} // namespace

VN_OBJECT_META_IMPL(TestRenderLiveCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> TestRenderLiveCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    // 目标就是派发解析出的那幅画面（`NeedsView` 已在命令体之前拒绝了没有它的情形）。
    auto* view = context != nullptr ? vn::appfw::gui::targetView(context->target()) : nullptr;
    auto* area = dynamic_cast<vn::appfw::gui::View3D*>(view);
    auto* request = area != nullptr ? area->viewer() : nullptr;
    if (request == nullptr) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Failed, String(u8"未找到主渲染视图"));
    }

    // Single running demo per process.
    static QTimer* s_timer = nullptr;
    if (s_timer != nullptr && s_timer->isActive()) {
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, String(u8"演示已在运行"));
    }

    // Keep an owning reference so the content outlives the passes binding it.
    auto scene = request->view()->scene();
    auto base  = addDemoTriangle(scene.get(), vn::Colorf(0.8f, 0.2f, 0.2f, 1.0f), u8"live_base", Vec3d(0.0, 0.0, -4.0));
    auto mover = addDemoTriangle(scene.get(), vn::Colorf(0.2f, 0.4f, 0.9f, 1.0f), u8"live_mover", Vec3d(3.0, 0.0, -6.0));

    // Each demo triangle lives under its own MatrixTransform as one leaf
    // Geometry child; grab the leaf for the visibility blink below.
    auto* mover_geom     = dynamic_cast<vn::graphics::Geometry*>(mover->children().front().get());
    const auto base_geom = vn::dynamic_pointer_cast<vn::graphics::Geometry>(base->children().front());
    const auto base_mat  = base_geom != nullptr ? vn::dynamic_pointer_cast<vn::graphics::Material>(base_geom->material()) : sptr<vn::graphics::Material>{};

    s_timer  = new QTimer(QCoreApplication::instance());
    int tick = 0;
    QObject::connect(s_timer, &QTimer::timeout, [=]() mutable {
        ++tick;
        const double t = tick * 0.05;

        // Node transform updates live (matrix path).
        mover->setMatrix(vn::math::translate(Vec3d(3.0 * std::cos(t), 1.2 * std::sin(t), -6.0)));

        // Node-level opacity oscillates (per-vertex alpha path).
        mover->setOpacity(0.2f + 0.8f * static_cast<float>(0.5 + 0.5 * std::sin(t)));

        // Geometry-level visibility blinks (child attach/detach path).
        mover_geom->setVisible((tick / 24) % 2 == 0);

        // Material base colour cycles through hues (per-material block path).
        const float c = static_cast<float>(t);
        base_mat->setBaseColor(vn::Colorf(0.5f + 0.5f * std::sin(c), 0.5f + 0.5f * std::sin(c + 2.1f), 0.5f + 0.5f * std::sin(c + 4.2f), 1.0f));

        area->requestFrame();
    });
    s_timer->start(33);

    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success, String(u8"实时渲染演示已启动"));
}

} // namespace vn::test_plugin
