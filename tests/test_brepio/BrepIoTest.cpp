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
#    include <BRep_Builder.hxx>
#    include <TopoDS_Compound.hxx>
#    include <TopoDS_Shape.hxx>

#    include <vine/brep/Assembly.hpp>
#    include <vine/brep/Body.hpp>
#    include <vine/brep/Part.hpp>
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

/**
 * @brief Writes a box as a STEP file grown past one scanner block by unreferenced points.
 *
 * @details
 * - The parse's progress is reported by the bytes the reader pulls out of the stream, so a document that fits one
 *   read reports its whole parse share in one step. The added CARTESIAN_POINT records are valid STEP entities no
 *   root references: they parse and the transferred solid is still the box.
 *
 * @param dir Directory the file is written into.
 * @return The written path; empty when the box STEP could not be written or has no DATA section end.
 */
std::filesystem::path writeLargeBoxStep(const std::filesystem::path& dir)
{
    const std::filesystem::path box_path = writeBoxStep(dir);
    if (box_path.empty()) {
        return {};
    }

    std::ifstream      source(box_path, std::ios::binary);
    std::ostringstream accumulated;
    accumulated << source.rdbuf();
    std::string text = accumulated.str();

    const std::string file_end    = "END-ISO-10303-21;";
    const std::size_t file_end_at = text.rfind(file_end);
    const std::size_t data_end_at =
      file_end_at == std::string::npos ? std::string::npos : text.rfind("ENDSEC;", file_end_at);
    if (data_end_at == std::string::npos) {
        return {};
    }

    std::string extra;
    for (int index = 0; index < 4000; ++index) {
        extra += "#" + std::to_string(10000 + index) + "=CARTESIAN_POINT('',(0.,0.,0.));\n";
    }
    text.insert(data_end_at, extra);

    const std::filesystem::path large_path = dir / "large.step";
    std::ofstream               out(large_path, std::ios::binary);
    out << text;
    out.close();
    return large_path;
}

/**
 * @brief Writes a STEP assembly with one part holding two bodies and returns its bytes.
 *
 * @details
 * - Two bodies give the assembly conversion two progress steps after the parse (0.15) and transfer (0.75), so a
 *   stop requested at 0.92 lands inside conversion rather than after the whole read.
 *
 * @return The STEP bytes, or empty when the fixture could not be built.
 */
std::string twoBodyAssemblyStep()
{
    const auto box_body = [](const vn::brep::BodyId id, const double size) -> vn::sptr<const vn::brep::Body> {
        auto shape = vn::make_shared<vn::models::BrepShape>();
        shape->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(size, size, size).Shape()));
        return vn::brep::makeBody(id, shape);
    };
    const vn::sptr<const vn::brep::Body> first  = box_body(vn::brep::BodyId(1u), 2.0);
    const vn::sptr<const vn::brep::Body> second = box_body(vn::brep::BodyId(2u), 4.0);
    if (first == nullptr || second == nullptr) {
        return {};
    }

    const auto part = vn::make_shared<vn::brep::Part>(
      vn::brep::PartId(1u), vn::String::fromUtf8("two_body_part"),
      std::vector<vn::sptr<const vn::brep::Body>>{ first, second });
    vn::brep::Occurrence occurrence;
    occurrence.id     = vn::brep::OccurrenceId(1u);
    occurrence.target = part->id();
    const auto root = vn::make_shared<vn::brep::AssemblyDefinition>(
      vn::brep::AssemblyId(1u), vn::String::fromUtf8("root"),
      std::vector<vn::brep::Occurrence>{ occurrence });
    std::vector<vn::sptr<const vn::brep::Part>> parts{ part };
    std::vector<vn::sptr<const vn::brep::AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<vn::brep::Assembly>(root->id(), std::move(definitions), std::move(parts));

    std::ostringstream step;
    if (BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step) != IoError::Ok) {
        return {};
    }
    return step.str();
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

TEST(BrepIoTest, ReadingALargeStepFileReportsProgressInsideTheParse)
{
    // The parse owns kParseShare (0.15) of the read's scale and reports it by the bytes the OCCT scanner pulls from
    // the stream, so a document several scanner blocks long announces positions below the parse share's end; a parse
    // reported as one step when it returns could only announce 0.15 and up.
    constexpr double kParseShare = 0.15;

    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_parse";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeLargeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    ProgressTrace trace;
    BrepLoader    loader;
    auto          loaded = loader.load(path, trace.start());
    ASSERT_TRUE(loaded) << "the grown box STEP reads";
    EXPECT_TRUE(loaded.value()->isValid());

    bool inside_parse = false;
    for (const double position : trace.positions()) {
        if (position > 0.0 && position < kParseShare) {
            inside_parse = true;
        }
    }
    EXPECT_TRUE(inside_parse) << "the parse reported nothing before its share ended";
    (void)expectInteriorProgress(trace);

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, ReadingALargeStepStreamReportsProgressInsideTheParse)
{
    constexpr double kParseShare = 0.15;

    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_parse_stream";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeLargeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    std::ifstream      file(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << file.rdbuf();
    file.close();
    ASSERT_FALSE(bytes.str().empty()) << "the grown box STEP has content";
    std::istringstream image(bytes.str(), std::ios::binary);

    ProgressTrace trace;
    BrepLoader    loader;
    auto          loaded = loader.load(image, BrepFormat::Step, trace.start());
    ASSERT_TRUE(loaded) << "the grown box STEP stream reads";
    EXPECT_TRUE(loaded.value()->isValid());

    bool inside_parse = false;
    for (const double position : trace.positions()) {
        if (position > 0.0 && position < kParseShare) {
            inside_parse = true;
        }
    }
    EXPECT_TRUE(inside_parse) << "the stream parse reported nothing before its share ended";
    (void)expectInteriorProgress(trace);

    std::filesystem::remove_all(dir);
}

TEST(BrepIoTest, ReadingABrepFileReportsProgressThroughItsReader)
{
    // A BREP read has no translation phase: OCCT's own read progress (its shape set's geometry scopes) fills the
    // range, so the bar moves between the endpoints there too.
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_progress_brep";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    auto solid = vn::make_shared<vn::models::BrepShape>();
    solid->setShape(std::make_shared<const TopoDS_Shape>(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()));
    const std::filesystem::path path = dir / "box.brep";
    BrepExporter                exporter;
    ASSERT_EQ(exporter.exportAs(*solid, BrepFormat::Brep, path), IoError::Ok);

    ProgressTrace trace;
    BrepLoader    loader;
    auto          loaded = loader.load(path, trace.start());
    ASSERT_TRUE(loaded) << "the box BREP reads";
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

TEST(BrepIoTest, CancellingInsideTheStepParseStopsTheScanBeforeTheParseShareEnds)
{
    // The parse stage owns kParseShare (0.15) of the load's scale. A stop requested at 0.05 must end the stream scan
    // at the next read instead of letting the scanner consume the rest of the document: the parse completes its
    // remaining share to 0.15, but no interior position between the stop and that end is announced.
    const auto dir = std::filesystem::temp_directory_path() / "vn_brepio_parse_cancel";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = writeLargeBoxStep(dir);
    ASSERT_FALSE(path.empty());

    const auto expect_stopped_in_parse = [](ProgressTrace& trace) {
        bool stop_announced       = false;
        bool continued_after_stop = false;
        for (const double position : trace.positions()) {
            if (!stop_announced) {
                stop_announced = position >= 0.05;
            }
            else if (position < 0.15 - 1e-9) {
                continued_after_stop = true;
            }
        }
        EXPECT_TRUE(stop_announced) << "the parse reported progress past the stop threshold";
        EXPECT_FALSE(continued_after_stop) << "the parse kept reading after the stop instead of ending the stream";
    };

    ProgressTrace trace;
    trace.stopAt(0.05);
    BrepLoader loader;
    auto       loaded = loader.load(path, trace.start());
    ASSERT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error(), IoError::Cancelled);
    expect_stopped_in_parse(trace);

    ProgressTrace assembly_trace;
    assembly_trace.stopAt(0.05);
    auto assembly = loader.loadAssembly(path, assembly_trace.start());
    ASSERT_FALSE(assembly.ok());
    EXPECT_EQ(assembly.error(), IoError::Cancelled);
    expect_stopped_in_parse(assembly_trace);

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

TEST(BrepIoTest, AssemblyReadReportsProgressInItsConversionBand)
{
    // Parse owns 0.15 and transfer 0.75 of an assembly read; conversion owns the last 0.10 and reports per body, so
    // a two-body assembly announces a position inside that band before reaching the end.
    constexpr double kConversionStart = 1.0 - 0.10;
    const std::string step = twoBodyAssemblyStep();
    ASSERT_FALSE(step.empty());

    ProgressTrace      trace;
    BrepLoader         loader;
    std::istringstream image(step, std::ios::binary);
    auto               loaded = loader.loadAssembly(image, BrepFormat::Step, trace.start());
    ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
    EXPECT_TRUE(loaded.value() != nullptr);

    bool in_conversion = false;
    for (const double position : trace.positions()) {
        if (position > kConversionStart + 1e-9 && position < 1.0) {
            in_conversion = true;
        }
    }
    EXPECT_TRUE(in_conversion) << "the assembly conversion reported nothing before its share ended";
    (void)expectInteriorProgress(trace);
}

TEST(BrepIoTest, CancellingInsideTheAssemblyConversionAnswersCancelledAndCachesNothing)
{
    // Conversion owns [0.90, 1.0]; completed body progress crosses 0.92 and requests the stop, so the conversion
    // refuses the snapshot and caches nothing.
    const std::string step = twoBodyAssemblyStep();
    ASSERT_FALSE(step.empty());

    ProgressTrace trace;
    trace.stopAt(0.92);
    BrepLoader loader;
    {
        std::istringstream image(step, std::ios::binary);
        auto               loaded = loader.loadAssembly(image, BrepFormat::Step, trace.start());
        ASSERT_FALSE(loaded.ok());
        EXPECT_EQ(loaded.error(), IoError::Cancelled);
    }

    bool reached_conversion = false;
    for (const double position : trace.positions()) {
        if (position >= 0.90 - 1e-9 && position < 1.0) {
            reached_conversion = true;
        }
    }
    EXPECT_TRUE(reached_conversion) << "the stop was requested inside conversion, not before or after it";

    std::istringstream again(step, std::ios::binary);
    auto               after_cancel = loader.loadAssembly(again, BrepFormat::Step);
    ASSERT_TRUE(after_cancel) << vn::io::ioErrorName(after_cancel.error());
    EXPECT_TRUE(after_cancel.value() != nullptr);
}

TEST(BrepIoTest, BrepAssemblyReportsConversionProgressAndCancelsAndCachesNothing)
{
    TopoDS_Compound compound;
    BRep_Builder    builder;
    builder.MakeCompound(compound);
    builder.Add(compound, BRepPrimAPI_MakeBox(2.0, 2.0, 2.0).Shape());
    builder.Add(compound, BRepPrimAPI_MakeBox(4.0, 4.0, 4.0).Shape());
    auto solid = vn::make_shared<vn::models::BrepShape>();
    solid->setShape(std::make_shared<const TopoDS_Shape>(compound));

    std::ostringstream bytes;
    ASSERT_EQ(BrepExporter().exportAs(*solid, BrepFormat::Brep, bytes), IoError::Ok);
    const std::string image = bytes.str();

    ProgressTrace trace;
    BrepLoader    loader;
    {
        std::istringstream input(image, std::ios::binary);
        auto               loaded = loader.loadAssembly(input, BrepFormat::Brep, trace.start());
        ASSERT_TRUE(loaded) << vn::io::ioErrorName(loaded.error());
        const vn::sptr<const vn::brep::Assembly> assembly = *loaded;
        ASSERT_EQ(assembly->parts().size(), 1u);
        ASSERT_EQ(assembly->parts()[0]->bodies().size(), 2u);
        EXPECT_EQ(assembly->parts()[0]->bodies()[0]->id(), vn::brep::BodyId(1u));
        EXPECT_EQ(assembly->parts()[0]->bodies()[1]->id(), vn::brep::BodyId(2u));

        bool in_conversion = false;
        for (const double position : trace.positions()) {
            if (position > 0.90 + 1e-9 && position < 1.0) {
                in_conversion = true;
            }
        }
        EXPECT_TRUE(in_conversion) << "the BREP conversion reported nothing before its share ended";
    }

    BrepLoader     cancel_loader;
    ProgressTrace cancel_trace;
    cancel_trace.stopAt(0.92);
    {
        std::istringstream input(image, std::ios::binary);
        auto               cancelled = cancel_loader.loadAssembly(input, BrepFormat::Brep, cancel_trace.start());
        ASSERT_FALSE(cancelled.ok());
        EXPECT_EQ(cancelled.error(), IoError::Cancelled);
    }

    std::istringstream again(image, std::ios::binary);
    auto               after_cancel = cancel_loader.loadAssembly(again, BrepFormat::Brep);
    ASSERT_TRUE(after_cancel) << vn::io::ioErrorName(after_cancel.error());
    EXPECT_TRUE(after_cancel.value() != nullptr);
}
#endif
