#pragma once

#include <cstddef>
#include <filesystem>
#include <span>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/logging/Log.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/meshio/MeshLoader.hpp>
#include <vine/meshstudio/MeshOperations.hpp>
#include <vine/meshstudio/ModelDocument.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelPayload.hpp"

namespace vn::meshstudio
{

/**
 * @brief 给缺法线的网格补一套平滑法线（STL 这类来源只有面法线）。
 *
 * STL 只有面法线、没有顶点法线；前向内容程序要读法线，缺了就画成一片死黑。平滑（而不是按面复制顶点）是刻意
 * 的选择：它不改索引，因此不改变面板上那两个数（顶点数/三角形数）—— 视图怎么画不该让文档的几何事实变样。
 *
 * 算法本身不在这里：`ops::smoothNormals()` 是“这套平滑法线”唯一的实现，`generate_normals` 命令与聚类简化
 * 后的结果也走它 —— 打开器只决定“什么时候需要补”，不重复怎么补。
 *
 * @param model 就地补齐的模型（来源带了法线的网格不动）。
 */
inline void ensureSmoothNormals(vn::models::Model& model)
{
    for (const vn::models::Model::Entry& entry : model.meshes()) {
        vn::models::Mesh* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
            continue;
        }
        const std::span<const vn::math::Vec3f> positions = mesh->positions();
        if (positions.empty() || mesh->normals().size() == positions.size()) {
            continue; // 没有顶点，或来源已经带了（长度对得上才算带了）
        }
        if (mesh->triangleCount() == 0u) {
            continue; // 没有面就没有法线可算
        }
        ops::smoothNormals(*mesh);
    }
}

/**
 * @brief 把一个"磁盘上的网格文件"载荷读成模型文档。
 *
 * 这里是**打开器**：怎么读由它决定（见 appfw-document-model.md §5.1），谁造载荷谁只需要说清位置。它和内存载荷的
 * 打开器是同一形状，区别只有一处 —— 这个真的去调格式加载器。
 *
 * 用**本地的**加载器实例：选项在构造时给出，不共享可变状态；本地实例顺带让两次并发打开不抢同一个加载器
 * （`MeshLoader` 的缓存不线程安全）。
 *
 * @param payload 载荷：要读的文件路径。
 * @return 新文档（调用方拥有）；读不出来、或读出来不是三角网格时是空指针。
 */
inline vn::appfw::Document* openMeshFilePayload(const MeshFilePayload& payload)
{
    if (payload.file_path.empty()) {
        return nullptr;
    }

    // 结构要留下来（节点变换、多部件、每部件材质）：`load` 而不是摊平的 `loadMerged`。
    // 读法只有一处（ops::loadModel）：与批处理 convert 共用同一套“不换算坐标”的加载选项。
    auto loaded = ops::loadModel(payload.file_path);
    if (!loaded) {
        VN_LOGW("meshstudio: could not read '{}' ({})", payload.file_path.string(), vn::io::ioErrorName(loaded.error()));
        return nullptr;
    }
    auto model = loaded.take();

    // 查看器只画三角网格：一个都没有的模型（点云、纯 b-rep）不接受 —— 与以前"不是三角网格就拒"同一条规矩。
    std::size_t triangle_entries = 0;
    for (const vn::models::Model::Entry& entry : model->meshes()) {
        if (entry.mesh != nullptr && entry.mesh->shapeType() == vn::models::ShapeType::TriangleMesh) {
            ++triangle_entries;
        }
    }
    if (triangle_entries == 0) {
        VN_LOGW("meshstudio: '{}' holds no triangle mesh", payload.file_path.string());
        return nullptr;
    }

    ensureSmoothNormals(*model);

    // 名字取文件名：位置是载荷给的，怎么显示是文档的事（路径本身不进文档 —— 要重读就自己拷一份，见 §5.8）。
    return new ModelDocument(vn::String::fromLocal8Bit(payload.file_path.filename().string().c_str()), std::move(model));
}

} // namespace vn::meshstudio
