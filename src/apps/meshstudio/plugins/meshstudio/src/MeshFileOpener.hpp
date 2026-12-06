#pragma once

#include <utility>

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/logging/Log.hpp>
#include <vine/models/Mesh.hpp>
#include <vine/models/TriangleMesh.hpp>

#include "ModelDocument.hpp"
#include "ModelPayload.hpp"
#include "ModelRead.hpp"

namespace meshstudio
{

/**
 * @brief 把一个"内存里的网格"载荷读成模型文档。
 *
 * 与 openMeshFilePayload 是同一个问题的两扇门：内容程序读顶点法线，进入查看器的模型必须带。文件来源常常只有面
 * 法线（STL），内存来源（`open_test_model` 那种程序造的网格）更容易一个顶点法线都没有 —— 两次都是缺 location 1
 * 的管线在 vk 后端直接建不出来（`VUID-VkGraphicsPipelineCreateInfo-Input-07904`），而不是"画得不好看"。
 *
 * 补齐仍然只调 `kit::smoothNormals()` 这一个实现（`ensureSmoothNormals()` 决定**什么时候**需要补）；这里只
 * 决定这份载荷能不能进文档。
 *
 * @param payload 载荷：网格与显示名。
 * @return 新文档（调用方拥有）；没有网格的载荷不接（空指针，别的打开器还能收拾它）。
 */
inline vn::appfw::Document* openMeshPayload(const MeshPayload& payload)
{
    if (payload.mesh == nullptr) {
        return nullptr;
    }
    // 网格类型本身已经保证了"画得出三角形"（载荷装的就是 TriangleMesh）；法线是它保证不了的那一条。
    ensureSmoothNormals(*payload.mesh);
    return new ModelDocument(payload.name, payload.mesh);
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
 * - 读取、校验与补法线已经发生（`readModelFile()`），但这条载荷是可以被任何生产者造的，所以文档门口再走一遍
 *   **同一条**接受规则（`prepareModelForViewer()`）：一个模型能不能进查看器，由文档门口说了算，而不是靠生产者
 *   自觉（`G1`、`G4`）。规则是幂等的，读过的模型再走一遍只多一次扫描。
 * - 打开器仍是**唯一**建文档的地方，"一个模型怎样变成 `ModelDocument`"不会因为命令把读取挪到工作线程而出现第二
 *   个答案。
 * - 没有模型、或模型不合格时是空指针（原因已写进日志，别的打开器还能收拾它）；`source` 为空表示这份模型没有来源。
 *
 * @param payload 载荷：模型与文档身份。
 * @return 新文档（调用方拥有），或空指针。
 */
inline vn::appfw::Document* openLoadedModelPayload(const LoadedModelPayload& payload)
{
    if (payload.model == nullptr) {
        return nullptr;
    }
    if (const auto rejection = prepareModelForViewer(*payload.model)) {
        VN_LOGW("meshstudio: the loaded model {}", rejection->as_std_str());
        return nullptr;
    }
    return new ModelDocument(payload.display_name, payload.source, payload.model);
}

} // namespace meshstudio
