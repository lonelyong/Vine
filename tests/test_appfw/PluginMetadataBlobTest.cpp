// 元数据块（模块文件里、不映射模块就能读的那份元数据）的用例。
//
// 四件事要钉住：
//   1. 发现只读块，不跑插件的静态初始化（净化夹具：被加载就 abort）；
//   2. 块与库说的是同一份元数据（写入器与读取器同一个头，谁也不许漂）；
//   3. 块里写的 ABI 与宿主不符时，模块**在未被映射**的情况下被拒绝；
//   4. 插件声明的最小框架版本更高时，无论读块还是不读块，都在创建实例之前被拒。
// 另有兜底：没有块（或块损坏）的模块仍按老办法被发现。
#include <vine/appfw/Plugin.hpp>
#include <vine/appfw/PluginManager.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace
{

namespace fs = std::filesystem;

/**
 * @brief 每次调用都返回一个新的空目录：扫描只会看到本用例摆进去的夹具。
 */
fs::path freshPluginDirectory(const std::string& stem)
{
    static std::atomic<unsigned> dir_counter{ 0 };
    const fs::path               dir = fs::temp_directory_path() / (stem + "_" + std::to_string(dir_counter.fetch_add(1)));

    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    EXPECT_FALSE(ec) << "临时插件目录 '" << dir.string() << "' 建不出来: " << ec.message();
    return dir;
}

/**
 * @brief 把一份夹具库摆进一个空目录，返回那个目录。
 */
fs::path directoryWith(const fs::path& library)
{
    const fs::path  dir = freshPluginDirectory("vn_test_plugin_blob");
    std::error_code ec;
    fs::copy_file(library, dir / library.filename(), fs::copy_options::overwrite_existing, ec);
    EXPECT_FALSE(ec) << "夹具插件没拷进 '" << dir.string() << "': " << ec.message();
    return dir;
}

/**
 * @brief 读整个文件。
 */
std::vector<std::byte> readFile(const fs::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    EXPECT_TRUE(stream.is_open()) << "读不到 '" << file.string() << "'";
    const std::vector<char> bytes{ std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>() };
    std::vector<std::byte>  out(bytes.size());
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        out[index] = static_cast<std::byte>(bytes[index]);
    }
    return out;
}

void writeFile(const fs::path& file, const std::vector<std::byte>& bytes)
{
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(stream.is_open()) << "写不进 '" << file.string() << "'";
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    EXPECT_TRUE(stream.good());
}

/**
 * @brief 在库文件的一份副本里改写块头里的 ABI 版本（魔数之后的第二个 u32），返回副本的路径。
 */
fs::path copyWithAbiVersion(const fs::path& library, std::uint32_t abi_version)
{
    std::vector<std::byte> bytes = readFile(library);
    const auto             blob  = vn::appfw::findPluginInfoBlob(std::span<const std::byte>(bytes.data(), bytes.size()));
    EXPECT_TRUE(blob.has_value()) << "夹具库 '" << library.string() << "' 里没有元数据块";
    if (!blob.has_value()) {
        return {};
    }
    const std::size_t start  = static_cast<std::size_t>(blob->data() - bytes.data());
    const std::size_t offset = start + vn::appfw::kPluginInfoBlobMagic.size() + 4; // magic, then blob version, then ABI
    for (std::size_t byte = 0; byte < 4; ++byte) {
        bytes[offset + byte] = static_cast<std::byte>((abi_version >> (8u * byte)) & 0xFFu);
    }

    const fs::path dir  = freshPluginDirectory("vn_test_plugin_blob_abi");
    const fs::path copy = dir / library.filename();
    writeFile(copy, bytes);
    return dir;
}

/**
 * @brief 扫一遍目录，返回发现的插件行。
 */
std::vector<vn::appfw::PluginEntry> scan(const fs::path& directory)
{
    vn::appfw::PluginManager manager;
    vn::appfw::PluginManager::setBuiltInPluginDirectory(directory);
    manager.rescan();
    return manager.pluginEntries();
}

} // namespace

/**
 * @brief 发现只读元数据块：静态初始化会 abort 的插件被列出来，进程活着。
 *
 * 这是本设计的目的所在——§6.1 的"console 宿主列插件时被 GUI 插件的静态初始化带走"在这里被翻转成一条用例。
 */
TEST(PluginMetadataBlobTest, DiscoveryNeverRunsAPluginsStaticInitializer)
{
    const auto entries = scan(directoryWith(VN_POISONED_STATIC_INIT_PLUGIN));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().info.name, vn::String::fromUtf8("poisoned_static_init"));
    EXPECT_EQ(entries.front().state, vn::appfw::PluginState::Discovered);
}

/**
 * @brief 块的字段顺序正确：把一份已知夹具的块解出来，逐字段对。
 *
 * 写入器和读取器同处一个头，所以这里能钉住的是"写进去的是哪几个字段、按什么顺序"——两边一起写错时，只有与
 * 插件源码里的字面量对比才看得出来。
 */
TEST(PluginMetadataBlobTest, TheBlobDecodesTheDeclaredFields)
{
    const fs::path library = VN_POISONED_STATIC_INIT_PLUGIN;
    const auto     bytes   = readFile(library);
    const auto     blob    = vn::appfw::findPluginInfoBlob(std::span<const std::byte>(bytes.data(), bytes.size()));
    ASSERT_TRUE(blob.has_value()) << "夹具库必须带块：VN_DECLARE_PLUGIN 负责写它";
    const auto decoded = vn::appfw::parsePluginInfoBlob(*blob);
    ASSERT_TRUE(decoded.has_value());

    EXPECT_EQ(decoded->abi_version, VN_APPFW_PLUGIN_ABI_VERSION);
    EXPECT_EQ(decoded->framework_version, vn::String::fromUtf8(VN_APPFW_VERSION));
    EXPECT_EQ(decoded->info.uuid, vn::Uuid::parse(vn::String::fromUtf8("6a1b6d0e-0000-4000-8000-0000000000e1")));
    EXPECT_EQ(decoded->info.name, vn::String::fromUtf8("poisoned_static_init"));
    EXPECT_EQ(decoded->info.display_name, vn::String::fromUtf8("Poisoned static initializer"));
    EXPECT_EQ(decoded->info.version, vn::String::fromUtf8("0.1.0"));
    EXPECT_EQ(decoded->info.min_framework_version, vn::String::fromUtf8("1.0.0"));
    EXPECT_EQ(decoded->info.description,
              vn::String::fromUtf8("Test fixture whose static initializer aborts: discovery must read its metadata blob instead"));
    EXPECT_EQ(decoded->info.vendor, vn::String::fromUtf8("Vine"));
    EXPECT_TRUE(decoded->info.email.empty());
    EXPECT_TRUE(decoded->info.repo.empty());
    EXPECT_TRUE(decoded->info.icon.empty());
    EXPECT_TRUE(decoded->info.dependencies.empty());
}

/**
 * @brief 块声明另一个 ABI 时，模块在**未被映射**的情况下被拒绝。
 *
 * 夹具的静态初始化会 abort，所以这条用例同时证明：不兼容的模块连静态初始化都不会被跑（旧实现是握手之前就跑完了）。
 */
TEST(PluginMetadataBlobTest, AnIncompatibleBlobIsRefusedWithoutLoadingTheModule)
{
    const auto entries = scan(copyWithAbiVersion(VN_POISONED_STATIC_INIT_PLUGIN, 999u));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().state, vn::appfw::PluginState::Unavailable);
    EXPECT_NE(entries.front().detail.find(vn::String::fromUtf8("999")), vn::String::npos) << "拒绝理由要点名它报告的 ABI";
}

/**
 * @brief 没有块（这里：块被改坏）的模块仍按老办法被发现。
 *
 * 兜底是设计的一部分——树外插件、被 strip 或被加壳的模块都走这条路。这里用**安全**的夹具，兜底的 dlopen 才有意义。
 */
TEST(PluginMetadataBlobTest, AModuleWithoutAReadableBlobIsDiscoveredByLoadingIt)
{
    const fs::path library = VN_HEADLESS_BOOT_PLUGIN;

    std::vector<std::byte> bytes = readFile(library);
    const auto             blob  = vn::appfw::findPluginInfoBlob(std::span<const std::byte>(bytes.data(), bytes.size()));
    ASSERT_TRUE(blob.has_value());
    const std::size_t magic = static_cast<std::size_t>(blob->data() - bytes.data());
    bytes[magic]            = static_cast<std::byte>('X'); // 块不再以魔数开头：扫描读不到，只能加载模块

    const fs::path dir  = freshPluginDirectory("vn_test_plugin_blob_broken");
    const fs::path copy = dir / library.filename();
    writeFile(copy, bytes);
    ASSERT_TRUE(std::filesystem::exists(copy));

    const auto entries = scan(dir);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().state, vn::appfw::PluginState::Discovered);
}

/**
 * @brief 块声明的最小框架版本高于宿主时，模块在**未被映射**的情况下被拒绝。
 *
 * 夹具的静态初始化会 abort，所以这条用例同时证明：框架版本不够的模块连静态初始化都不会
跑。
 */
TEST(PluginMetadataBlobTest, AFutureFrameworkBlobIsRefusedWithoutLoadingTheModule)
{
    const auto entries = scan(directoryWith(VN_FUTURE_FRAMEWORK_PLUGIN));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().state, vn::appfw::PluginState::Unavailable);
    EXPECT_NE(entries.front().detail.find(vn::String::fromUtf8("999.0.0")), vn::String::npos)
        << "拒绝理由要点名插件要求的框架版本";
}

/**
 * @brief 没有块、只能加载后问元数据的模块，同样按最小框架版本拒绝。
 *
 * 这是同一条规则的另一个读者：queryLibrary() 在 ABI 握手之后、创建实例之前回答
它。夹具是安全的，
 * 所以这条路径能真正走到 dlopen。
 */
TEST(PluginMetadataBlobTest, AModuleWithoutABlobIsRefusedByItsFrameworkFloor)
{
    const auto entries = scan(directoryWith(VN_FUTURE_FRAMEWORK_DYNAMIC_PLUGIN));

    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries.front().state, vn::appfw::PluginState::Unavailable);
    EXPECT_NE(entries.front().detail.find(vn::String::fromUtf8("999.0.0")), vn::String::npos)
        << "拒绝理由要点名插件要求的框架版本";
}
