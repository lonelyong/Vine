#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <vine/Ptr.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/io/IoError.hpp>

#if defined(VN_BREPIO_HAS_OCCT)
#    include <memory>

#    include <BRepPrimAPI_MakeBox.hxx>
#    include <TopoDS_Shape.hxx>
#endif

using vn::brepio::BrepExporter;
using vn::brepio::BrepFormat;
using vn::brepio::BrepLoader;
using vn::brepio::formatFromPath;
using vn::brepio::formatName;
using vn::io::IoError;

namespace
{

/**
 * @brief Whether this build has a backend. The tests below state the contract for both builds instead of assuming one.
 */
bool hasBackend()
{
    return !BrepLoader::supportedExtensions().empty();
}

} // namespace

TEST(BrepIoTest, FormatVocabularyIsTheReadContract)
{
    // The extension lookup names the format whether or not a backend is linked: naming a format and being able to read
    // it are two different facts.
    EXPECT_EQ(formatFromPath("part.stp"), BrepFormat::Step);
    EXPECT_EQ(formatFromPath("part.step"), BrepFormat::Step);
    EXPECT_EQ(formatFromPath("part.igs"), BrepFormat::Iges);
    EXPECT_EQ(formatFromPath("part.iges"), BrepFormat::Iges);
    EXPECT_EQ(formatFromPath("part.IGES"), BrepFormat::Iges);
    EXPECT_EQ(formatFromPath("part.brep"), BrepFormat::Brep);
    EXPECT_EQ(formatFromPath("part.stl"), BrepFormat::Unknown);
    EXPECT_EQ(formatFromPath("part.txt"), BrepFormat::Unknown);
    EXPECT_EQ(formatFromPath("part"), BrepFormat::Unknown) << "no extension names no format";

    EXPECT_STREQ(formatName(BrepFormat::Step), "step");
    EXPECT_STREQ(formatName(BrepFormat::Unknown), "Unknown");
}

TEST(BrepIoTest, TheExtensionListNamesWhatTheLoaderCanOpen)
{
    // With a backend the list holds every spelling the table declares; without one it is empty, because offering a STEP
    // file this build would refuse is worse than offering none.
    if (hasBackend()) {
        EXPECT_EQ(BrepLoader::supportedExtensions().size(), 5u);
        for (const char* extension : { ".stp", ".step", ".igs", ".iges", ".brep" }) {
            EXPECT_TRUE(BrepLoader::supportedExtensions().contains(vn::String::fromUtf8(extension))) << extension;
        }
    }
    else {
        EXPECT_TRUE(BrepLoader::supportedExtensions().empty());
    }
}

TEST(BrepIoTest, LoadRefusesWithAValueNotAnException)
{
    // A failure is a classified value: no throw, no null without a reason.
    BrepLoader loader;

    auto unknown = loader.load("part.txt");
    ASSERT_FALSE(unknown) << "an extension the table does not name is refused before any read";
    EXPECT_EQ(unknown.error(), IoError::Unsupported);

    auto missing = loader.load("vn_no_such_part.step");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error(), hasBackend() ? IoError::NotFound : IoError::Unsupported);

    std::istringstream garbage("this is not a solid");
    auto               by_stream = loader.load(garbage, BrepFormat::Step);
    ASSERT_FALSE(by_stream);
    EXPECT_EQ(by_stream.error(), hasBackend() ? IoError::InvalidData : IoError::Unsupported);

    loader.clearCache(); // callable in both builds
}

TEST(BrepIoTest, AnUnknownStreamFormatIsUnsupported)
{
    BrepLoader         loader;
    std::istringstream in("anything");
    auto               result = loader.load(in, BrepFormat::Unknown);
    ASSERT_FALSE(result) << "a stream has no extension, so the format must be stated";
    EXPECT_EQ(result.error(), IoError::Unsupported);
}

TEST(BrepIoTest, ExportWithoutAShapeIsInvalidData)
{
    vn::models::BrepShape shape; // no shape: there is nothing to write, backend or not

    BrepExporter       exporter;
    std::ostringstream out;
    EXPECT_EQ(exporter.exportAs(shape, BrepFormat::Step, out), IoError::InvalidData);

    auto source = exporter.createSource(vn::sptr<const vn::models::BrepShape>{}, BrepFormat::Step);
    ASSERT_NE(source, nullptr) << "the source contract is never-null; the refusal travels in error()";
    EXPECT_EQ(source->size(), 0u);
    EXPECT_EQ(source->error(), IoError::InvalidData);
}

TEST(BrepIoTest, AnEmptyShapeIsNotValid)
{
    vn::models::BrepShape shape;
    EXPECT_EQ(shape.shape(), nullptr);
    EXPECT_FALSE(shape.isValid());

    auto owned = vn::make_shared<vn::models::BrepShape>();
    owned->setShape({}); // clearing is allowed and leaves it invalid
    EXPECT_FALSE(owned->isValid());
}

#if defined(VN_BREPIO_HAS_OCCT)
TEST(BrepIoTest, ExportsABoxAndReadsItBack)
{
    // A real solid through every declared format: writer, reader, and the fingerprint cache that links them.
    auto solid = vn::make_shared<vn::models::BrepShape>();
    solid->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
    ASSERT_TRUE(solid->isValid());

    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_roundtrip";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    BrepExporter exporter;
    BrepLoader   loader;

    const struct Case {
        BrepFormat  format;
        const char* name;
    } cases[] = {
        { BrepFormat::Step, "box.step" },
        { BrepFormat::Iges, "box.igs"  },
        { BrepFormat::Brep, "box.brep" },
    };

    for (const Case& item : cases) {
        const auto path = dir / item.name;
        EXPECT_EQ(exporter.exportAs(*solid, item.format, path), IoError::Ok) << item.name;
        ASSERT_TRUE(std::filesystem::exists(path)) << item.name;

        auto loaded = loader.load(path);
        ASSERT_TRUE(loaded) << item.name;
        EXPECT_TRUE(loaded.value()->isValid()) << item.name;

        // The same bytes through the stream entry hit the same cache entry.
        std::ifstream      file(path, std::ios::binary);
        std::ostringstream bytes;
        bytes << file.rdbuf();
        std::istringstream image(bytes.str(), std::ios::binary);
        auto               by_stream = loader.load(image, item.format);
        ASSERT_TRUE(by_stream) << item.name;
        EXPECT_EQ(by_stream.value().get(), loaded.value().get()) << "content, not the path, keys the cache";
    }

    // The lazy source writes the same content the stream entry does.
    auto source = exporter.createSource(solid, BrepFormat::Step);
    ASSERT_NE(source, nullptr);
    EXPECT_GT(source->size(), 0u) << "asking for the size is the first pull";
    EXPECT_EQ(source->error(), IoError::Ok);

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, ReadsAndWritesANonAsciiPath)
{
    // The readers receive the path as UTF-8 bytes (what OCCT's OSD_OpenStream decodes on Windows), so a file whose
    // directory or name is outside the platform's ANSI code page opens exactly like an ASCII one.
    auto solid = vn::make_shared<vn::models::BrepShape>();
    solid->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));

    const auto dir = std::filesystem::temp_directory_path() /
                     std::filesystem::path(std::u8string(u8"vn_brepio_unicode_模型"));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    BrepExporter exporter;
    BrepLoader   loader;

    const struct Case {
        BrepFormat     format;
        const char8_t* name;
    } cases[] = {
        { BrepFormat::Step, u8"盒-模型.step" },
        { BrepFormat::Iges, u8"盒-模型.igs"  },
        { BrepFormat::Brep, u8"盒-模型.brep" },
    };

    for (const Case& item : cases) {
        const auto path = dir / std::filesystem::path(std::u8string(item.name));
        ASSERT_EQ(exporter.exportAs(*solid, item.format, path), IoError::Ok) << formatName(item.format);
        ASSERT_TRUE(std::filesystem::exists(path)) << formatName(item.format);

        auto loaded = loader.load(path);
        ASSERT_TRUE(loaded) << formatName(item.format);
        EXPECT_TRUE(loaded.value()->isValid()) << formatName(item.format);
    }

    std::filesystem::remove_all(dir);
}

#include <chrono>
#include <cstdio>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <STEPControl_Reader.hxx>
#include <Message_ProgressIndicator.hxx>

class TempOctProgress : public Message_ProgressIndicator
{
public:
    void Show(const Message_ProgressScope& theScope, const bool isForce) override
    {
        (void)theScope;
        (void)isForce;
        ++calls;
        last = GetPosition();
        if (last > 0.0 && last < 1.0) {
            ++intermediate;
        }
    }

    bool UserBreak() override
    {
        return false;
    }

    int    calls{ 0 };
    int    intermediate{ 0 };
    double last{ 0.0 };
};

class TempAbortProgress : public Message_ProgressIndicator
{
public:
    void Show(const Message_ProgressScope&, const bool) override
    {
        ++calls;
        if (calls >= 100) {
            abort_ = true;
        }
    }

    bool UserBreak() override
    {
        return abort_;
    }

    int  calls{ 0 };
    bool abort_{ false };
};

TEST(BrepIoTest, TempAbortTransfer)
{
    const auto path = std::filesystem::path(std::u8string(u8"F:/models/总装-打磨版.STEP"));
    if (!std::filesystem::exists(path)) {
        GTEST_SKIP();
    }
    const auto u8 = path.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());

    STEPControl_Reader reader;
    const auto st = reader.ReadFile(utf8.c_str());
    const auto t1 = std::chrono::steady_clock::now();
    TempAbortProgress progress;
    const auto roots_done = reader.TransferRoots(progress.Start());
    const auto t2 = std::chrono::steady_clock::now();
    const auto shape = reader.OneShape();
    std::printf("abort: status=%d roots=%d ms=%lld calls=%d shapeNull=%d\n",
                static_cast<int>(st), roots_done,
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count()),
                progress.calls, shape.IsNull() ? 1 : 0);
    std::fflush(stdout);
}

TEST(BrepIoTest, TempBoxProgress)
{
    auto box = vn::make_shared<vn::models::BrepShape>();
    box->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
    const auto path = std::filesystem::temp_directory_path() / "vn_brepio_temp_box.step";
    BrepExporter exporter;
    ASSERT_EQ(exporter.exportAs(*box, BrepFormat::Step, path), IoError::Ok);
    const auto u8 = path.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());

    STEPControl_Reader reader;
    ASSERT_EQ(reader.ReadFile(utf8.c_str()), IFSelect_RetDone);
    TempOctProgress progress;
    reader.TransferRoots(progress.Start());
    std::printf("box: calls=%d intermediate=%d last=%.4f\n", progress.calls, progress.intermediate, progress.last);
    std::fflush(stdout);
    std::filesystem::remove(path);

    auto sphere = vn::make_shared<vn::models::BrepShape>();
    sphere->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeSphere(2.0).Shape()));
    const auto sphere_path = std::filesystem::temp_directory_path() / "vn_brepio_temp_sphere.step";
    ASSERT_EQ(exporter.exportAs(*sphere, BrepFormat::Step, sphere_path), IoError::Ok);
    const auto s8 = sphere_path.u8string();
    const std::string sutf8(reinterpret_cast<const char*>(s8.data()), s8.size());
    STEPControl_Reader sreader;
    ASSERT_EQ(sreader.ReadFile(sutf8.c_str()), IFSelect_RetDone);
    TempOctProgress sprogress;
    sreader.TransferRoots(sprogress.Start());
    std::printf("sphere: calls=%d intermediate=%d last=%.4f\n", sprogress.calls, sprogress.intermediate, sprogress.last);
    std::fflush(stdout);
    std::filesystem::remove(sphere_path);
}
#endif
