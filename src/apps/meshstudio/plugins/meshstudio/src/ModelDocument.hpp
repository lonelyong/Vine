#pragma once

#include <cstddef>
#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/ContentDocument.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/brep/TopologyMap.hpp>
#include <vine/models/MixedMesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/QuadMesh.hpp>
#include <vine/models/TriangleMesh.hpp>
#include <vine/logging/Log.hpp>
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
    ModelDocument(vn::String name, vn::sptr<vn::models::Model> model,
                  vn::sptr<const vn::brep::TopologyMap> topology_map = {})
      : name_(std::move(name))
    {
        installSlot(std::move(model), std::move(topology_map));
        count(slot_.model.get(), parts_by_node_, vertices_, triangles_, parts_);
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
    ModelDocument(vn::String name, vn::appfw::DocumentSource source, vn::sptr<vn::models::Model> model,
                  vn::sptr<const vn::brep::TopologyMap> topology_map = {})
      : ModelDocument(std::move(name), std::move(model), std::move(topology_map))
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
            slot_.model = std::move(model);
        }
        count(slot_.model.get(), parts_by_node_, vertices_, triangles_, parts_);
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
     * @brief 部件数（面板的第三个数）：拓扑无关模型数 entry，带拓扑侧车的模型数画的节点。
     *
     * @details
     * - 拓扑无关模型保持原有口径：同一个网格挂两个节点算一份数据，只数 entry。
     * - 带 `brep::TopologyMap` 的模型里一个实体节点引用多个 chunk entry，chunk 不是用户级部件，所以只数画 entry 的节点。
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
        return slot_.model.get();
    }

    /**
     * @brief 返回文档持有的模型（只读）。
     *
     * @return 借用的模型，随文档一起消失；没有模型时是空指针。
     */
    vn::rptr<const vn::models::Model> model() const
    {
        return slot_.model.get();
    }

    /**
     * @brief 文档模型的共享句柄：类型的 `content` 回调造内容载荷时用它（DocumentTypeRegistration::content）。
     *
     * @return 共享的模型；空文档时是空句柄。
     */
    vn::sptr<vn::models::Model> sharedModel() const
    {
        return slot_.model;
    }

    /**
     * @brief Returns the optional topology-map sidecar paired with the current model slot.
     *
     * @return Borrowed topology map, or null when the model is topology-less or its map was invalidated.
     */
    vn::rptr<const vn::brep::TopologyMap> topologyMap() const
    {
        return slot_.topology_map.get();
    }

    /**
     * @brief Returns the shared topology-map handle of the current paired slot.
     *
     * @return Shared map handle, or an empty handle when there is no valid topology map.
     */
    vn::sptr<const vn::brep::TopologyMap> sharedTopologyMap() const
    {
        return slot_.topology_map;
    }

    /**
     * @brief Returns the current slot revision token.
     *
     * @details
     * - The token belongs to the paired document slot, not to `models::Model` or `brep::TopologyMap`. Every adoption,
     *   replacement or committed edit advances it by one.
     * - Element selection is paired with the topology-map instance rather than this token: a `Preserve` edit advances
     *   the token while keeping the same map and selection valid, whereas a replacement, invalidation or a map
     *   discarded by `matchesModel()` changes the map and drops the selection.
     *
     * @return Monotonic slot revision (starts at 0 for a freshly constructed document).
     */
    std::uint64_t revision() const noexcept
    {
        return revision_;
    }

    /**
     * @brief How a committed edit treats the topology-map sidecar.
     */
    enum class TopologyUpdate : std::uint8_t
    {
        /// A range-changing edit that cannot preserve element spans; the map is dropped.
        Invalidate,
        /// An edit that leaves entry indices and element ranges intact (for example normal authoring); the map stays.
        Preserve,
    };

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
        commitChange(TopologyUpdate::Invalidate);
    }

    /**
     * @brief Announces a committed edit with an explicit topology-map update policy.
     *
     * @details
     * - Both policies advance the slot revision once and recount the model. `Invalidate` drops the topology map because
     *   the generic kit operations report only whether the model changed, not a triangle/entry remap; `Preserve` keeps
     *   the map when the edit only rewrote channels that element spans do not address (for example normals).
     * - The caller states the policy after the operation, so generic kit code never needs to know `brep::TopologyMap`.
     *
     * @param update Whether the edit preserves the topology map's element spans.
     */
    void commitChange(TopologyUpdate update)
    {
        ++revision_;
        if (update == TopologyUpdate::Invalidate) {
            slot_.topology_map.reset();
        }
        count(slot_.model.get(), parts_by_node_, vertices_, triangles_, parts_);
        vn::appfw::ContentDocument::commitChange();
    }

    /**
     * @brief 整体替换模型（接管所有权），随后按 commitChange() 广播。
     *
     * @param model 新模型；可以为空（“空模型”）。
     */
    void replaceModel(vn::sptr<vn::models::Model> model,
                      vn::sptr<const vn::brep::TopologyMap> topology_map = {})
    {
        installSlot(std::move(model), std::move(topology_map));
        commitChange(TopologyUpdate::Preserve);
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
    void adoptSourceModel(vn::sptr<vn::models::Model> model,
                          vn::sptr<const vn::brep::TopologyMap> topology_map = {})
    {
        installSlot(std::move(model), std::move(topology_map));
        ++revision_;
        count(slot_.model.get(), parts_by_node_, vertices_, triangles_, parts_);
        vn::appfw::ContentDocument::adoptContent();
    }

  private:
    /**
     * @brief Installs one paired model + optional topology-map slot and refreshes the part-count policy.
     *
     * @details
     * - The topology map is accepted only when every span in it fits the paired @p model
     *   (`brep::TopologyMap::matchesModel()`): a payload can carry a map from another model or another revision, and
     *   resolving such records would silently select or highlight the wrong elements. A mismatched map is discarded
     *   rather than installed (`G4`, `brep-display.md` 2.9).
     * - The part-count policy is chosen by the fact that a topology map was supplied, not by whether it survived this
     *   check: a chunked B-rep model still counts nodes as parts after its map is invalidated or discarded.
     *
     * @param model          New model; may be null.
     * @param topology_map   Optional topology map paired with @p model.
     */
    void installSlot(vn::sptr<vn::models::Model> model,
                     vn::sptr<const vn::brep::TopologyMap> topology_map)
    {
        const bool supplied_topology = topology_map != nullptr;
        if (supplied_topology && (model == nullptr || !topology_map->matchesModel(*model))) {
            VN_LOGW("meshstudio: discarded a topology map that does not fit the paired model");
            topology_map.reset();
        }
        slot_          = ModelSlot{ std::move(model), std::move(topology_map) };
        parts_by_node_ = supplied_topology;
    }

    /**
     * @brief 数一遍模型的规模（顶点、三角形、部件）。
     *
     * @details
     * - 顶点数和三角形数按 entry 汇总；带拓扑侧车的 chunk 模型里一条 `LineMesh` 边块计 0 个三角形。
     * - 拓扑无关模型按 entry 数部件（同一网格挂两个节点仍是一份数据）；带拓扑侧车的模型按画至少一个 entry 的节点数
     *   部件（一个实体节点引用多个 chunk entry，chunk 不是用户级部件）。
     *
     * @param model         要数的模型；nullptr 时三个输出都置 0。
     * @param parts_by_node 部件是否按画 entry 的节点计，而不是按 entry 计。
     * @param vertices      输出：顶点数。
     * @param triangles     输出：三角形数。
     * @param parts         输出：部件数。
     */
    static void count(const vn::models::Model* model,
                      bool parts_by_node,
                      std::size_t& vertices,
                      std::size_t& triangles,
                      std::size_t& parts)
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
            if (!parts_by_node) {
                ++parts; // topology-less models keep the entry-count part definition
            }
            if (const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get())) {
                vertices += mesh->vertexCount();
                triangles += meshTriangleCount(*mesh);
            }
        }
        if (parts_by_node) {
            // A chunk entry is not a product part: a part is a model node that draws at least one entry (the solid).
            for (const vn::models::Model::Node& node : model->nodes()) {
                if (!node.meshes.empty()) {
                    ++parts;
                }
            }
        }
    }

  private:
    /// One paired model + optional topology-map slot; the pair is replaced and invalidated together.
    struct ModelSlot {
        vn::sptr<vn::models::Model>           model;
        vn::sptr<const vn::brep::TopologyMap> topology_map;
    };

    vn::String    name_;
    ModelSlot     slot_;
    /// Monotonic paired-slot revision; advanced by every adoption, replacement or committed edit.
    std::uint64_t revision_{ 0 };
    /// Part-count policy: true for a topology-backed chunk model (part = drawing node, not chunk entry).
    bool                                 parts_by_node_{ false };
    std::size_t                          vertices_{ 0 };
    std::size_t                          triangles_{ 0 };
    std::size_t                          parts_{ 0 };
};

} // namespace meshstudio
