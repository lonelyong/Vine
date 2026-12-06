#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <utility>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/io/IoError.hpp>
#include <vine/logging/Log.hpp>
#include <vine/math/Vector3.hpp>
#include <vine/progress/ProgressRange.hpp>
#include <vine/progress/ProgressScope.hpp>
#include <meshstudio/kit/Operations.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelDocument.hpp"
#include "ModelPayload.hpp"

namespace meshstudio
{

/**
 * @brief 给缺法线的网格补一套平滑法线（STL 这类来源只有面法线）。
 *
 * STL 只有面法线、没有顶点法线；前向内容程序要读法线，缺了就画成一片死黑。平滑（而不是按面复制顶点）是刻意
 * 的选择：它不改索引，因此不改变面板上那两个数（顶点数/三角形数）—— 视图怎么画不该让文档的几何事实变样。
 *
 * 算法本身不在这里：`kit::smoothNormals()` 是“这套平滑法线”唯一的实现，`generate_normals` 命令与聚类简化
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
        kit::smoothNormals(*mesh);
    }
}

/**
 * @brief 把一个"内存里的网格"载荷读成模型文档。
 *
 * 与 openMeshFilePayload 是同一个问题的两扇门：内容程序读顶点法线，进入查看器的模型必须带。文件来源常常只有面
 * 法线（STL），内存来源（`open_test_model` 那种程序造的网格）更容易一个顶点法线都没有 —— 两次都是缺 location 1
 * 的管线在 vk 后端直接建不出来（`VUID-VkGraphicsPipelineCreateInfo-Input-07904`），而不是"画得不好看"。
 *
 * 补齐仍然只调 `kit::smoothNormals()` 这一个实现；这里只决定"什么时候需要补"。
 *
 * @param payload 载荷：网格与显示名。
 * @return 新文档（调用方拥有）；没有网格的载荷不接（空指针，别的打开器还能收拾它）。
 */
inline vn::appfw::Document* openMeshPayload(const MeshPayload& payload)
{
    if (payload.mesh == nullptr) {
        return nullptr;
    }
    auto* document = new ModelDocument(payload.name, payload.mesh);
    vn::models::Model* const model = document->model();
    if (model != nullptr) {
        ensureSmoothNormals(*model);
    }
    return document;
}

/**
 * @brief 一个模型文件读出来的结果：模型（连同文档需要的身份），或者“为什么没有模型”。
 *
 * @details
 * - 两扇门共用同一条读取规则：`openMeshFilePayload()`（打开）与 `reload_document`（重读当前文档的来源）都调
 *   `readModelFile()`，所以“一个文件变成什么模型”只有一处答案（meshstudio-reload.md 2.3）。
 * - `display_name` 与 `source` 是文档需要的身份，由**读它的这一处**算出来（文件名、`file` scheme + 路径）：
 *   打开命令把读取放到工作线程后，仍用同一份身份建文档，不必把“名字怎么取、来源怎么写”再抄一遍。
 * - `reason` 是**诊断**（英文，不翻译）：打开器把它写进日志，命令把它放进 `Failed` 的 message 给用户看 ——
 *   失败原因随结果走，而不是只留在日志里。
 * - 两个字段互斥：`model != nullptr` 表示读成功（`reason` 为空），否则 `reason` 说明被拒的原因；
 *   `display_name` / `source` 只在成功时有值。
 */
struct ModelFileRead {
    vn::intrusive_ptr<vn::models::Model> model;
    vn::String                           display_name;
    vn::appfw::DocumentSource            source;
    vn::String                           reason;
};

/**
 * @brief 读一个网格文件，应用查看器的读取规则（保留结构、拒收没有三角面的模型、补平滑法线）。
 *
 * @details
 * - 用**本地的**加载器实例（`kit::loadModel()`）：选项在构造时给出，不共享可变状态；本地实例顺带让两次并发读
 *   不抢同一个加载器（`MeshLoader` 的缓存不线程安全）。
 * - 读取规则只有这一处：`load` 而不是摊平的 `loadMerged`（节点变换、多部件、每部件材质要留下来），没有三角面的
 *   模型不接受，缺法线的网格补平滑法线。
 * - 它不知道文档、视图或命令：读文件是它唯一的活儿，失败时用 `reason` 说明。
 * - `progress` 让一次打开成为可观察、可放弃的运行：本函数开一个 `ProgressScope`，加载器（含字节级读取）占前
 *   `0.9`，校验与补法线占最后 `0.1`（函数返回时关）。取消走同一个 range 的 `isCancelled()` —— 加载器现在读到
 *   一半也能被打断，并回答 `IoError::Cancelled`。
 *
 * @param path     要读的文件路径。
 * @param progress 本次运行在调用者刻度上占的那一段（按值传入、被消费）；空 = 不观察。
 * @return 模型与文档身份，或说明为什么没有模型的句子；不会返回一个“半个模型”。
 */
inline ModelFileRead readModelFile(const std::filesystem::path& path, vn::progress::ProgressRange progress)
{
    ModelFileRead read;
    if (path.empty()) {
        read.reason = vn::String(u8"no file was named");
        return read;
    }

    // 一张刻度两段：加载器（读取 + 建模）拥有前 0.9，校验与补法线拥有最后 0.1，最后一段在函数返回时关。
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        read.reason = vn::String(u8"the operation was cancelled");
        return read;
    }

    auto loaded = kit::loadModel(path, scope.next(0.9));
    if (!loaded) {
        if (loaded.error() == vn::io::IoError::Cancelled) {
            read.reason = vn::String(u8"the operation was cancelled");
            return read;
        }
        read.reason = vn::String(u8"could not read ") + kit::pathText(path) + vn::String(u8" (") +
                      vn::String::fromUtf8(vn::io::ioErrorName(loaded.error())) + vn::String(u8")");
        return read;
    }
    auto model = loaded.take();

    vn::progress::ProgressScope tail(scope.next(0.1), {}, 1.0);

    // 查看器只画三角网格：一个都没有的模型（点云、纯 b-rep）不接受 —— 与以前"不是三角网格就拒"同一条规矩。
    std::size_t triangle_entries = 0;
    for (const vn::models::Model::Entry& entry : model->meshes()) {
        if (entry.mesh != nullptr && entry.mesh->shapeType() == vn::models::ShapeType::TriangleMesh) {
            ++triangle_entries;
        }
    }
    if (triangle_entries == 0) {
        read.reason = kit::pathText(path) + vn::String(u8" holds no triangle mesh");
        return read;
    }

    // The stop request is honoured before the last phase: authoring normals over a model the caller will discard is
    // work nobody asked for.
    if (scope.isCancelled()) {
        read.reason = vn::String(u8"the operation was cancelled");
        return read;
    }

    ensureSmoothNormals(*model);

    // 名字取文件名：位置是载荷给的，怎么显示是文档的事。
    // 来源记下来（scheme "file" + 路径的 UTF-8 拼写）：重读按它走，save 将来也按它写（meshstudio-reload.md 2.2）。
    read.display_name   = vn::String::fromLocal8Bit(path.filename().string().c_str());
    read.source.scheme  = u8"file";
    read.source.address = vn::String(path.u8string());
    read.model          = std::move(model);
    return read;
}

/**
 * @brief readModelFile() with nothing observing it.
 *
 * @param path 要读的文件路径。
 * @return 模型与文档身份，或说明为什么没有模型的句子。
 */
inline ModelFileRead readModelFile(const std::filesystem::path& path)
{
    return readModelFile(path, vn::progress::ProgressRange{});
}

/**
 * @brief 把一个"磁盘上的网格文件"载荷读成模型文档。
 *
 * 这里是**打开器**：怎么读由它决定（见 appfw-document-model.md §5.1），谁造载荷谁只需要说清位置。它和内存载荷的
 * 打开器是同一形状，区别只有一处 —— 这个真的去调格式加载器。
 *
 * 读取规则不在这一层：`readModelFile()` 是它与 `reload_document` 共用的那一条，这里只把结果变成文档。
 *
 * @param payload 载荷：要读的文件路径。
 * @return 新文档（调用方拥有）；读不出来、或读出来不是三角网格时是空指针（原因已写进日志）。
 */
inline vn::appfw::Document* openMeshFilePayload(const MeshFilePayload& payload)
{
    ModelFileRead read = readModelFile(payload.file_path);
    if (read.model == nullptr) {
        VN_LOGW("meshstudio: {}", read.reason.as_std_str());
        return nullptr;
    }

    // 名字与来源由 readModelFile() 一起算好（它读的就是这个文件），打开器只把结果变成文档。
    return new ModelDocument(read.display_name, std::move(read.source), std::move(read.model));
}

/**
 * @brief 把一个"已经读好的模型"载荷变成文档（打开命令的工作线程那一半之后）。
 *
 * @details
 * - 读取、校验与补法线已经发生（`readModelFile()`），这里只是文档的构造：打开器仍是**唯一**建文档的地方，
 *   "一个模型怎样变成 `ModelDocument`"不会因为命令把读取挪到工作线程而出现第二个答案（`G1`）。
 * - 没有模型时是空指针（别的打开器还能收拾它）；`source` 为空表示这份模型没有来源。
 *
 * @param payload 载荷：模型与文档身份。
 * @return 新文档（调用方拥有），或空指针。
 */
inline vn::appfw::Document* openLoadedModelPayload(const LoadedModelPayload& payload)
{
    if (payload.model == nullptr) {
        return nullptr;
    }
    return new ModelDocument(payload.display_name, payload.source, payload.model);
}

} // namespace meshstudio
