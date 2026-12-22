#pragma once

#include <cstddef>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/Ptr.hpp>

namespace meshstudio
{

/**
 * @brief The triangles one mesh draws, whatever its face layout.
 *
 * @details
 * - A triangle mesh answers its own count; a quad or mixed mesh is triangulated first (the same conversion the
 *   renderer and the exporter apply), because "triangles" is the number the panel and the size readout mean.
 * - One implementation: `ModelDocument`'s totals and the structure panel's per-part row both call this, so a new
 *   face layout changes one place.
 *
 * @param mesh Mesh to count; borrowed.
 * @return The triangle count, 0 for a mesh with no face layout.
 */
inline std::size_t meshTriangleCount(const vn::models::Mesh& mesh)
{
    if (const auto* triangle = vn::obj_cast<vn::models::TriangleMesh>(&mesh)) {
        return triangle->triangleCount();
    }
    if (const auto* quad = vn::obj_cast<vn::models::QuadMesh>(&mesh)) {
        return quad->toTriangleMesh()->triangleCount();
    }
    if (const auto* mixed = vn::obj_cast<vn::models::MixedMesh>(&mesh)) {
        return mixed->toTriangleMesh()->triangleCount();
    }
    return 0;
}

/**
 * @brief 模型查看器的文档：一份已经解析好的模型（节点树 + 网格 + 材质），外加"它是谁"。
 *
 * 文档只拿**数据**，不碰渲染：视图（把文档变成屏幕上的东西）是文档的消费者，由宿主在窗口就绪之后建 —— 见
 * appfw-document-model.md 3.1.5 的分工。把载荷变成这个对象的活儿在打开器里（MeshStudioPlugin 登记的那两个）。
 *
 * 文档持的是 `models::Model` 而不是一个摊平的网格：**结构是模型的一部分**（节点变换、多部件、每部件材质），
 * 摊平发生在视图那一侧（`sceneFromModel` 把节点树变成场景节点），文档不该先把信息丢掉再让视图去猜。内存载荷
 * （一个网格）由第二个构造函数**包成单节点模型**，于是两种载荷在文档里只有一种形状。
 *
 * 类型 id 是 `"model"`（kTypeId）：查看器**一种文档类型吃多种载荷**（内存网格 / 磁盘上的网格文件）。编辑器要
 * 把 mesh 与 b-rep 分成两个类型（操作逻辑不同），那只是登记方式不同 —— 框架不需要为这两种应用分叉。
 *
 * 来源（`Document::source()`）由打开器在构造时写进来：文档只**保存**它，不解释它；重读（`reload_document`）与将来的
 * save 都按同一个来源走，所以文档里没有第二份“原始模型”（见 meshstudio-reload.md 2.2）。
 */
class ModelDocument : public vn::appfw::ContentDocument {
  public:
    /// 登记用的类型 id：registerType() 与 typeId() 必须说同一个，面板也按它认文档。
    static constexpr const char8_t* kTypeId = u8"model";

  public:
    /**
     * @brief 造一份模型文档（模型已经带结构）。
     *
     * @param name 显示名（面板与将来的标签页用它；真实场景是文件名或包内路径）。
     * @param model 解析好的模型；可以为空（"空模型"，三个数都会是 0）。
     */
    ModelDocument(vn::String name, vn::sptr<vn::models::Model> model)
      : name_(std::move(name))
      , model_(std::move(model))
    {
        count(model_.get(), vertices_, triangles_, parts_);
    }

    /**
     * @brief 造一份**从某个来源读出来**的模型文档（文件那条路）。
     *
     * @details
     * - 来源是框架的值（scheme + 地址）：打开器知道东西在哪，所以它把位置写成来源；文档只保存，不解释。
     * - 记下来源是“重读这份内容”和将来 save 的唯一答案，`export` 与编辑都不改它（meshstudio-reload.md 2.2 / C4）。
     *
     * @param name   显示名（文件打开时是文件名）。
     * @param source 来源；无效的来源（空 scheme）表示“没有东西可以写回”，也就是一份无来源文档。
     * @param model  解析好的模型；可以为空（“空模型”）。
     */
    ModelDocument(vn::String name, vn::appfw::DocumentSource source, vn::sptr<vn::models::Model> model)
      : ModelDocument(std::move(name), std::move(model))
    {
        setSource(std::move(source));
    }

    /**
     * @brief 造一份只有**一个网格**的模型文档（内存载荷那条路）。
     *
     * 网格被包成一个单节点、单位变换、单个 entry 的 `models::Model`：文档对外只有"一个模型"这一种形状，
     * 视图因此不需要为两种载荷写两套。
     *
     * @param name 显示名。
     * @param mesh 解析好的网格；可以为空（空模型）。
     */
    ModelDocument(vn::String name, vn::sptr<vn::models::TriangleMesh> mesh)
      : name_(std::move(name))
    {
        if (mesh != nullptr) {
            auto                    model = vn::make_shared<vn::models::Model>();
            vn::models::Model::Node node;
            node.name   = name_;
            node.meshes = { 0U };
            vn::models::Model::Entry entry;
            entry.mesh = std::move(mesh);
            model->setNodes({ std::move(node) });
            model->setMeshes({ std::move(entry) });
            model->setRoot(0U);
            model_ = std::move(model);
        }
        count(model_.get(), vertices_, triangles_, parts_);
    }

  public:
    vn::String typeId() const override
    {
        return vn::String(kTypeId);
    }

    /**
     * @brief 显示名（面板与标签页用它）。
     *
     * @return 文档标题。
     */
    vn::String title() const override
    {
        return name_;
    }

    /**
     * @brief 脏文档仍然可以关闭：产品没有安装关闭询问，也没有 undo，拒绝关闭会把用户困住。
     *
     * @details
     * - 内容现在可以通过外壳的 save / save-as 经注册格式写回（`appfw-document-model.md` 2.12），但本产品还没装
     *   关闭询问；`meshstudio.md` `N5` / `../backlog/meshstudio.md` `M5` 会把拒绝关闭与询问一起落地，再收紧这里。
     *
     * @return 恒为 true：没有可回答的关闭询问，拒绝只会让文档关不掉。
     */
    bool canClose() const override
    {
        return true;
    }

  public:
    /**
     * @brief 顶点数（面板显示的第一个数）：模型里各 entry 的顶点数之和。
     *
     * @return 顶点总数；没有模型时是 0。
     */
    std::size_t vertexCount() const
    {
        return vertices_;
    }

    /**
     * @brief 三角形数（面板显示的第二个数）：模型里各三角网格 entry 的三角形数之和。
     *
     * @return 三角形总数；没有模型时是 0。
     */
    std::size_t triangleCount() const
    {
        return triangles_;
    }

    /**
     * @brief 部件数（面板的第三个数）：模型里可画的 entry 个数。
     *
     * @details
     * - 同一网格挂两个节点算一个部件 —— 它是一份数据。
     *
     * @return 部件数；没有模型时是 0。
     */
    std::size_t partCount() const
    {
        return parts_;
    }

    /**
     * @brief 返回文档持有的模型（可变：命令会就地改它或整体替换）。
     *
     * @return 借用的模型，随文档一起消失；没有模型时是空指针。
     */
    vn::rptr<vn::models::Model> model()
    {
        return model_.get();
    }

    /**
     * @brief 返回文档持有的模型（只读）。
     *
     * @return 借用的模型，随文档一起消失；没有模型时是空指针。
     */
    vn::rptr<const vn::models::Model> model() const
    {
        return model_.get();
    }

    /**
     * @brief 文档模型的共享句柄：类型的 `content` 回调造内容载荷时用它（DocumentTypeRegistration::content）。
     *
     * @return 共享的模型；空文档时是空句柄。
     */
    vn::sptr<vn::models::Model> sharedModel() const
    {
        return model_;
    }

    /**
     * @brief 就地改完模型后调用：重算规模、标脏、发 changed()。
     *
     * @details
     * - 命令在 `model()` 上原地修改，改完只调这一个入口，于是“文档内容变了”只有一种广播方式；
     *   视图重建场景、面板重读数字都订阅同一个信号。
     * - 基类负责标脏与广播；本类先重算面板要读的三个数，再交给基类（ContentDocument::commitChange）。
     */
    void commitChange() override
    {
        count(model_.get(), vertices_, triangles_, parts_);
        vn::appfw::ContentDocument::commitChange();
    }

    /**
     * @brief 整体替换模型（接管所有权），随后按 commitChange() 广播。
     *
     * @param model 新模型；可以为空（“空模型”）。
     */
    void replaceModel(vn::sptr<vn::models::Model> model)
    {
        model_ = std::move(model);
        commitChange();
    }

    /**
     * @brief 装上“来源刚读出来的内容”：接管所有权、重算规模、清脏、发一次 changed()。
     *
     * @details
     * - 与 replaceModel() 相对：那个是一次**编辑**（标脏），这个是内容等于来源（清脏）；来源本身不变。
     * - 一次广播：视图与面板看到的新内容与 `isDirty() == false` 是同一时刻的事实，不存在“新内容 + 仍然脏”的中间态。
     * - 不是编辑，所以不产生历史条目；undo 落地后由调用方清栈（meshstudio-reload.md 2.5 / C6）。
     *
     * @param model 来源读出来的模型；可以为空（“来源现在读出来是空模型”）。
     */
    void adoptSourceModel(vn::sptr<vn::models::Model> model)
    {
        model_ = std::move(model);
        count(model_.get(), vertices_, triangles_, parts_);
        vn::appfw::ContentDocument::adoptContent();
    }

  private:
    /**
     * @brief 数一遍模型的规模（按 entry 算，不按节点引用算）。
     *
     * @details
     * - 同一网格挂两个节点仍是一份数据，所以只数 entry。
     *
     * @param model     要数的模型；nullptr 时三个输出都置 0。
     * @param vertices  输出：顶点数。
     * @param triangles 输出：三角形数。
     * @param parts     输出：部件数。
     */
    static void count(const vn::models::Model* model, std::size_t& vertices, std::size_t& triangles, std::size_t& parts)
    {
        vertices  = 0;
        triangles = 0;
        parts     = 0;
        if (model == nullptr) {
            return;
        }
        for (const vn::models::Model::Entry& entry : model->meshes()) {
            if (entry.mesh == nullptr) {
                continue;
            }
            ++parts;
            if (const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get())) {
                vertices += mesh->vertexCount();
                triangles += meshTriangleCount(*mesh);
            }
        }
    }

  private:
    vn::String                           name_;
    vn::sptr<vn::models::Model> model_;
    std::size_t                          vertices_{ 0 };
    std::size_t                          triangles_{ 0 };
    std::size_t                          parts_{ 0 };
};

} // namespace meshstudio
