#pragma once

#include <filesystem>

#include <vine/Object.hpp>
#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/intrusive_ptr.hpp>
#include <vine/models/Model.hpp>
#include <vine/models/TriangleMesh.hpp>

namespace meshstudio
{

/**
 * @brief 载荷一：**内存里已经解析好**的网格，外加一个给人看的名字。
 *
 * 载荷必须派生 `Object` 并且带自己的元数据（`VN_OBJECT_META_DECL` + 恰好一处 `VN_OBJECT_META_IMPL`）：它的 `Type`
 * 就是打开器的登记键（见 appfw-document-model.md 3.1.2）。框架既不解释载荷的内容，也不拷贝它 —— 载荷只在 `open()`
 * 调用期间被借用，要留下来的东西由造载荷的人或文档类型自己拷。
 */
struct MeshPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// 显示名（面板与标题用它）。
    vn::String name;

    /// 解析好的网格；空表示"这份载荷里没有模型"，打开器会拒绝它。
    vn::intrusive_ptr<vn::models::TriangleMesh> mesh;
};

/**
 * @brief 载荷二：磁盘上的一个网格**文件**，由打开器去读。
 *
 * 这就是"查看器一种类型吃多种载荷"：两个载荷类型、两个打开器、同一个文档类型。和载荷一放在一起，是为了让
 * "谁解析"这件事看得见 —— **打开器**解析（这里它调 `MeshLoader`），而层上层（谁造载荷）只需要说清楚东西在哪。
 *
 * @note 位置写成 `std::filesystem::path`：这条载荷表达的就是"磁盘上的一个文件"。**从 Vfs 读模型现在是通的** ——
 *       `MeshLoader::loadMerged(std::istream&, format_hint)` 早就有，`load(std::istream&, format_hint)` 也已落地，
 *       用 `vn::io::DataSourceStream` 包一个 `VfsEntrySource` 就能读包里的模型；那需要的是**另一条载荷**（带
 *       Vfs 或字节），不是改这条（见 appfw-document-model.md §5 与 §12）。
 */
struct MeshFilePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// 要读的模型文件路径。
    std::filesystem::path file_path;
};

/**
 * @brief 载荷三：**已经读好**的模型，外加文档需要的身份（显示名与来源）。
 *
 * @details
 * - 这一条载荷是"读取与建文档分开"的形状：`open_mesh` 把慢的那一半（读文件、校验、补法线）放到工作线程上做，
 *   回到应用线程后再用这份载荷把模型变成文档。**解析仍然只有一处**——命令用的读取规则就是打开器用的那一条
 *   （`readModelFile()`），载荷只携带结果，不重新解释文件（`G1`）。
 * - 打开器的职责不变：只有打开器建文档，所以"一个模型怎样变成一个 `ModelDocument`"仍是一处答案。打开器同时
 *   会再走一遍**同一条**接受规则（`prepareModelForViewer()`，`ModelRead.hpp`）：这条载荷可以被任何生产者造出来，
 *   所以"模型合不合格"由文档门口说了算，不靠生产者自觉（`G1`、`G4`）。
 * - `source` 可以为空（scheme 为空 = 没有来源，因此不可重读）：由造载荷的人说明来源，载荷不发明它。
 */
struct LoadedModelPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    /// 显示名（面板与标题用它）；读文件的路径算出它（文件名）。
    vn::String display_name;

    /// 文档来源；空 scheme = 没有来源（与 `MeshPayload` 建出的文档相同）。
    vn::appfw::DocumentSource source;

    /// 已经读好的模型；空表示"这份载荷里没有模型"，打开器会拒绝它。
    vn::intrusive_ptr<vn::models::Model> model;
};

} // namespace meshstudio
