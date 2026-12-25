#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <stop_token>
#include <string>
#include <vector>

#include <vine/Ptr.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/models/BrepShape.hpp>
#include <vine/io/IoError.hpp>
#include <vine/progress/ProgressIndicator.hpp>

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

#if defined(VN_BREPIO_HAS_OCCT)
/**
 * @brief A real progress indicator plus the positions it announced, and an optional stop request.
 *
 * @details
 * - The indicator coalesces announcements to whole percent steps, so the recorded `position()` is what a presenter
 *   sees, not every intermediate value the loader computed.
 * - A test can ask it to request a stop on the first announcement at or past a position, which stops a run mid-flight
 *   without a second thread.
 */
class ProgressTrace {
  public:
    ProgressTrace()
      : indicator_(source_.get_token())
    {
        indicator_.setPositionCallback([this] {
            const double position = indicator_.position();
            positions_.push_back(position);
            if (stop_at_ >= 0.0 && position >= stop_at_) {
                source_.request_stop();
            }
        });
    }

    /**
     * @brief Starts a new run and drops what the reset itself announced.
     *
     * @return The root range covering [0, 1] for the new run.
     */
    vn::progress::ProgressRange start()
    {
        vn::progress::ProgressRange root = indicator_.start();
        positions_.clear();
        return root;
    }

    /**
     * @brief Requests a stop on the first announced position at or past @p position.
     *
     * @param position Position in [0, 1] where the stop is requested.
     */
    void stopAt(const double position)
    {
        stop_at_ = position;
    }

    /// The run's stop source.
    std::stop_source& source() noexcept
    {
        return source_;
    }

    /// The positions announced by the callback, in order.
    const std::vector<double>& positions() const noexcept
    {
        return positions_;
    }

  private:
    std::stop_source                source_;          // Produces the token the indicator observes.
    vn::progress::ProgressIndicator indicator_;       // Announces positions; the callback records them.
    std::vector<double>             positions_;       // Positions in announcement order.
    double                          stop_at_{ -1.0 }; // Requests a stop once an announcement reaches it.
};

/**
 * @brief Checks that a trace is monotonic, moves between the endpoints and ends at 1.0.
 *
 * @param trace Trace recorded by an observed load.
 * @return The number of announcements the trace recorded.
 */
std::size_t expectInteriorProgress(const ProgressTrace& trace)
{
    const std::vector<double>& positions = trace.positions();
    EXPECT_FALSE(positions.empty()) << "the read reported no progress";
    bool saw_interior = false;
    for (std::size_t index = 0; index < positions.size(); ++index) {
        EXPECT_GE(positions[index], 0.0);
        EXPECT_LE(positions[index], 1.0);
        if (index > 0) {
            EXPECT_LE(positions[index - 1], positions[index]) << "progress went backwards at report " << index;
        }
        if (positions[index] > 0.0 && positions[index] < 1.0) {
            saw_interior = true; // the trace moved BETWEEN the endpoints: OCCT progress really reached the indicator
        }
    }
    EXPECT_TRUE(saw_interior) << "the trace reaches 1.0 without reporting anything in between";
    EXPECT_DOUBLE_EQ(positions.back(), 1.0);
    return positions.size();
}
#endif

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

namespace
{

/**
 * @brief Writes a box as a STEP file in @p dir and answers the path.
 *
 * @param dir Directory the file is written into.
 * @return The written path; empty when the export failed.
 */
std::filesystem::path writeBoxStep(const std::filesystem::path& dir)
{
    auto solid = vn::make_shared<vn::models::BrepShape>();
    solid->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
    const std::filesystem::path path = dir / "box.step";
    BrepExporter                exporter;
    if (exporter.exportAs(*solid, BrepFormat::Step, path) != IoError::Ok) {
        return {};
    }
    return path;
}

} // namespace

TEST(BrepIoTest, ReadingAStepFileReportsProgressBetweenTheEndpoints)
{
    // OCCT's translation reports entity-level progress through its own indicator; the loader forwards it to the
    // range's scale, so a read handed a range moves the bar between 0 and 1 rather than jumping at the end.
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    ProgressTrace trace;
    BrepLoader    loader;
    auto          loaded = loader.load(path, trace.start());
    ASSERT_TRUE(loaded) << "the box STEP reads";
    EXPECT_TRUE(loaded.value()->isValid());
    (void)expectInteriorProgress(trace);

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, ReadingAStepStreamReportsProgressBetweenTheEndpoints)
{
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_stream";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    std::ifstream      file(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << file.rdbuf();
    file.close();
    ASSERT_FALSE(bytes.str().empty()) << "the box STEP has content";
    std::istringstream image(bytes.str(), std::ios::binary);

    ProgressTrace trace;
    BrepLoader    loader;
    auto          loaded = loader.load(image, BrepFormat::Step, trace.start());
    ASSERT_TRUE(loaded) << "the box STEP stream reads";
    EXPECT_TRUE(loaded.value()->isValid());
    (void)expectInteriorProgress(trace);

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, CancellingInsideTheOcctTranslationAnswersCancelledAndCachesNothing)
{
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_cancel";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    ProgressTrace trace;
    trace.stopAt(0.5); // past the parse's share, so the stop lands inside the OCCT translation
    BrepLoader loader;
    auto       loaded = loader.load(path, trace.start());
    ASSERT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), IoError::Cancelled);

    const std::vector<double>& positions = trace.positions();
    ASSERT_FALSE(positions.empty());
    bool reached_stop = false;
    for (const double position : positions) {
        if (position >= 0.5 && position < 1.0) {
            reached_stop = true; // the announcement inside the translation is what asked for the stop
        }
    }
    EXPECT_TRUE(reached_stop) << "the stop was requested inside the translation, not after it finished";

    // A stopped read must not leave a partial solid in the cache: a fresh read of the same file answers a whole shape.
    auto again = loader.load(path);
    ASSERT_TRUE(again) << vn::io::ioErrorName(again.error());
    EXPECT_TRUE(again.value()->isValid());

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, CancellingBeforeTheReadAnswersCancelled)
{
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_stop";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    ProgressTrace path_trace;
    path_trace.source().request_stop();
    BrepLoader loader;
    auto       by_path = loader.load(path, path_trace.start());
    ASSERT_FALSE(by_path.ok());
    EXPECT_EQ(by_path.error(), IoError::Cancelled);

    std::ifstream      file(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << file.rdbuf();
    file.close();
    std::istringstream image(bytes.str(), std::ios::binary);

    ProgressTrace stream_trace;
    stream_trace.source().request_stop();
    auto by_stream = loader.load(image, BrepFormat::Step, stream_trace.start());
    ASSERT_FALSE(by_stream.ok());
    EXPECT_EQ(by_stream.error(), IoError::Cancelled);

    std::filesystem::remove_all(dir);
}
#endif
