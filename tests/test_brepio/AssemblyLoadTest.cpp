#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>
#include <vine/brep/Assembly.hpp>
#include <vine/brep/Body.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brep/Edit.hpp>
#include <vine/brep/Part.hpp>
#include <vine/brep/Topology.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/brepio/BrepLoader.hpp>
#include <vine/io/IoError.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>

#if defined(VN_BREPIO_HAS_OCCT)
#    include <BRepPrimAPI_MakeBox.hxx>
#    include <BRep_Builder.hxx>
#    include <STEPCAFControl_Writer.hxx>
#    include <STEPControl_StepModelType.hxx>
#    include <TDataStd_Name.hxx>
#    include <TDF_Label.hxx>
#    include <TDocStd_Document.hxx>
#    include <TopLoc_Location.hxx>
#    include <TopoDS_Compound.hxx>
#    include <TopoDS_Shape.hxx>
#    include <XCAFApp_Application.hxx>
#    include <XCAFDoc_DocumentTool.hxx>
#    include <XCAFDoc_ShapeTool.hxx>
#    include <gp_Trsf.hxx>
#    include <gp_Vec.hxx>
#endif

using vn::brep::Assembly;
using vn::brep::AssemblyDefinition;
using vn::brep::AssemblyId;
using vn::brep::AssemblyEdit;
using vn::brep::Body;
using vn::brep::BodyId;
using vn::brep::Occurrence;
using vn::brep::OccurrenceId;
using vn::brep::Part;
using vn::brep::PartId;
using vn::brepio::BrepExporter;
using vn::brepio::BrepFormat;
using vn::brepio::BrepLoader;
using vn::io::IoError;

namespace
{

bool hasBackend()
{
    return !BrepLoader::supportedExtensions().empty();
}

/// One immutable body revision made from a box primitive, or null without a backend.
vn::sptr<const Body> boxBody(const BodyId id, const char8_t* name, const double size = 2.0)
{
    vn::models::Box box(static_cast<float>(size), static_cast<float>(size), static_cast<float>(size));
    box.setName(vn::String(name));
    const vn::sptr<vn::models::BrepShape> shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        return {};
    }
    return vn::brep::makeBody(id, shape);
}

/// One assembly with one shared part definition placed twice under a named root definition.
vn::sptr<const Assembly> sharedPartAssembly()
{
    const vn::sptr<const Body> body = boxBody(BodyId(1u), u8"box body");
    if (body == nullptr) {
        return {};
    }
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String(u8"shared_part"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String(u8"first");
    occurrences[0].target = part->id();
    occurrences[0].transform.element(0u, 3u) = 10.0;
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String(u8"second");
    occurrences[1].target = part->id();
    occurrences[1].transform.element(0u, 3u) = 20.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"assembly"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    return vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
}

#if defined(VN_BREPIO_HAS_OCCT)

/// Builds a STEP document with one assembly and two instances of one shared part definition.
std::string makeSharedPartAssemblyStep()
{
    const auto application = XCAFApp_Application::GetApplication();
    occ::handle<TDocStd_Document> document;
    application->NewDocument("MDTV-XCAF", document);
    const auto shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());

    const TopoDS_Shape part_shape = BRepPrimAPI_MakeBox(2.0, 4.0, 6.0).Shape();
    const TDF_Label     part_label = shape_tool->AddShape(part_shape, false);
    TDataStd_Name::Set(part_label, "shared_part");

    TopoDS_Compound empty_assembly;
    BRep_Builder builder;
    builder.MakeCompound(empty_assembly);
    const TDF_Label assembly_label = shape_tool->AddShape(empty_assembly, true);
    TDataStd_Name::Set(assembly_label, "assembly");

    gp_Trsf first;
    first.SetTranslation(gp_Vec(10.0, 0.0, 0.0));
    const TDF_Label first_instance = shape_tool->AddComponent(assembly_label, part_label, TopLoc_Location(first));
    TDataStd_Name::Set(first_instance, "first");

    gp_Trsf second;
    second.SetTranslation(gp_Vec(20.0, 0.0, 0.0));
    const TDF_Label second_instance = shape_tool->AddComponent(assembly_label, part_label, TopLoc_Location(second));
    TDataStd_Name::Set(second_instance, "second");
    shape_tool->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    EXPECT_TRUE(writer.Transfer(document, STEPControl_AsIs));
    std::ostringstream stream;
    EXPECT_EQ(writer.WriteStream(stream), IFSelect_RetDone);
    application->Close(document);
    return stream.str();
}

/// Builds a STEP document with one shared subassembly instanced twice under a root assembly.
std::string makeSharedSubassemblyStep()
{
    const auto application = XCAFApp_Application::GetApplication();
    occ::handle<TDocStd_Document> document;
    application->NewDocument("MDTV-XCAF", document);
    const auto shape_tool = XCAFDoc_DocumentTool::ShapeTool(document->Main());

    const TopoDS_Shape part_shape = BRepPrimAPI_MakeBox(2.0, 2.0, 2.0).Shape();
    const TDF_Label     part_label = shape_tool->AddShape(part_shape, false);
    TDataStd_Name::Set(part_label, "leaf_part");

    TopoDS_Compound sub_compound;
    BRep_Builder    builder;
    builder.MakeCompound(sub_compound);
    const TDF_Label sub_label = shape_tool->AddShape(sub_compound, true);
    TDataStd_Name::Set(sub_label, "subassembly");
    const TDF_Label sub_part = shape_tool->AddComponent(sub_label, part_label, TopLoc_Location());
    TDataStd_Name::Set(sub_part, "leaf");

    TopoDS_Compound root_compound;
    builder.MakeCompound(root_compound);
    const TDF_Label root_label = shape_tool->AddShape(root_compound, true);
    TDataStd_Name::Set(root_label, "root");
    gp_Trsf right;
    right.SetTranslation(gp_Vec(10.0, 0.0, 0.0));
    const TDF_Label left_instance = shape_tool->AddComponent(root_label, sub_label, TopLoc_Location());
    TDataStd_Name::Set(left_instance, "left");
    const TDF_Label right_instance = shape_tool->AddComponent(root_label, sub_label, TopLoc_Location(right));
    TDataStd_Name::Set(right_instance, "right");
    shape_tool->UpdateAssemblies();

    STEPCAFControl_Writer writer;
    writer.SetNameMode(true);
    EXPECT_TRUE(writer.Transfer(document, STEPControl_AsIs));
    std::ostringstream stream;
    EXPECT_EQ(writer.WriteStream(stream), IFSelect_RetDone);
    application->Close(document);
    return stream.str();
}

#endif

} // namespace

TEST(AssemblyLoadTest, SingleShapeStepRoundTripsIntoOneBody)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }

    vn::models::Box box(2.0f, 4.0f, 6.0f);
    box.setName(vn::String::fromUtf8("box"));
    const auto shape = vn::brep::makeBrep(box);
    ASSERT_NE(shape.get(), nullptr);

    std::ostringstream step;
    ASSERT_EQ(BrepExporter().exportAs(*shape, BrepFormat::Step, step), IoError::Ok);
    std::istringstream input(step.str());

    BrepLoader loader;
    const auto result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "an exported box should read back as a product";
    const vn::sptr<const Assembly> assembly = *result;
    ASSERT_NE(assembly.get(), nullptr);
    ASSERT_TRUE(assembly->root().isValid());
    ASSERT_NE(assembly->definition(assembly->root()), nullptr);
    ASSERT_EQ(assembly->parts().size(), 1u);
    ASSERT_NE(assembly->parts()[0].get(), nullptr);
    EXPECT_EQ(assembly->parts()[0]->id(), PartId(1u));
    ASSERT_EQ(assembly->parts()[0]->bodies().size(), 1u);
    ASSERT_NE(assembly->parts()[0]->bodies()[0].get(), nullptr);
    EXPECT_EQ(assembly->parts()[0]->bodies()[0]->id(), BodyId(1u));
    EXPECT_EQ(assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);
    EXPECT_EQ(assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Edge), 12u);
}

TEST(AssemblyLoadTest, StepAssemblyPreservesSharedDefinitionsInstancesAndNames)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const std::string step = makeSharedPartAssemblyStep();
    ASSERT_FALSE(step.empty());

    BrepLoader         loader;
    std::istringstream input(step);
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the shared-part STEP assembly should read";
    const vn::sptr<const Assembly> assembly = *result;
    ASSERT_NE(assembly.get(), nullptr);

    // One shared part definition, referenced by two occurrences under one shared root assembly definition.
    ASSERT_EQ(assembly->parts().size(), 1u);
    ASSERT_NE(assembly->parts()[0].get(), nullptr);
    ASSERT_EQ(assembly->parts()[0]->bodies().size(), 1u);
    EXPECT_EQ(assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);
    EXPECT_EQ(assembly->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Edge), 12u);

    const vn::rptr<const AssemblyDefinition> root = assembly->definition(assembly->root());
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->occurrences().size(), 2u);

    std::size_t instance_count = 0u;
    bool        saw_first_name = false;
    bool        saw_second_name = false;
    bool        saw_ten = false;
    bool        saw_twenty = false;
    for (const auto& occurrence : root->occurrences()) {
        ASSERT_TRUE(occurrence.placesPart());
        ASSERT_FALSE(occurrence.placesAssembly());
        ++instance_count;
        EXPECT_EQ(*occurrence.part(), assembly->parts()[0]->id());
        saw_first_name = saw_first_name || occurrence.name.as_std_str() == "first";
        saw_second_name = saw_second_name || occurrence.name.as_std_str() == "second";
        saw_ten = saw_ten || occurrence.transform.element(0, 3) == 10.0;
        saw_twenty = saw_twenty || occurrence.transform.element(0, 3) == 20.0;
    }
    EXPECT_EQ(instance_count, 2u);
    EXPECT_TRUE(saw_first_name);
    EXPECT_TRUE(saw_second_name);
    EXPECT_TRUE(saw_ten);
    EXPECT_TRUE(saw_twenty);
    EXPECT_EQ(assembly->parts()[0]->name().as_std_str(), std::string("shared_part"));
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, StepAssemblyKeepsSharedSubassemblyDefinitionInsteadOfExpandingIt)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const std::string step = makeSharedSubassemblyStep();
    ASSERT_FALSE(step.empty());

    BrepLoader         loader;
    std::istringstream input(step);
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the shared-subassembly STEP assembly should read";
    const vn::sptr<const Assembly> assembly = *result;
    ASSERT_NE(assembly.get(), nullptr);

    EXPECT_EQ(assembly->parts().size(), 1u);
    ASSERT_EQ(assembly->definitions().size(), 2u) << "root and one shared subassembly definition, not two copies";
    const vn::rptr<const AssemblyDefinition> root = assembly->definition(assembly->root());
    ASSERT_NE(root, nullptr);
    ASSERT_EQ(root->occurrences().size(), 2u);

    const std::optional<AssemblyId> sub_id = root->occurrences()[0].assembly();
    ASSERT_TRUE(sub_id.has_value());
    const vn::rptr<const AssemblyDefinition> sub = assembly->definition(*sub_id);
    ASSERT_NE(sub, nullptr);
    EXPECT_EQ(root->occurrences()[1].assembly(), sub->id());
    EXPECT_EQ(root->occurrences()[0].name.as_std_str(), std::string("left"));
    EXPECT_EQ(root->occurrences()[1].name.as_std_str(), std::string("right"));
    EXPECT_DOUBLE_EQ(root->occurrences()[1].transform.element(0, 3), 10.0);
    ASSERT_EQ(sub->occurrences().size(), 1u);
    ASSERT_TRUE(sub->occurrences()[0].placesPart());
    EXPECT_EQ(*sub->occurrences()[0].part(), assembly->parts()[0]->id());
    EXPECT_EQ(assembly->parts()[0]->name().as_std_str(), std::string("leaf_part"));
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, FileEntryReadsAndCachesImmutableAssembly)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP read needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const std::string step = makeSharedPartAssemblyStep();
    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brep_assembly_cache_test.step";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.good());
        out.write(step.data(), static_cast<std::streamsize>(step.size()));
        ASSERT_TRUE(out.good());
    }

    BrepLoader loader;
    const auto first = loader.loadAssembly(path);
    ASSERT_TRUE(first) << "file assembly read should succeed";
    const auto second = loader.loadAssembly(path);
    ASSERT_TRUE(second);
    EXPECT_EQ(first->get(), second->get()) << "the content cache returns the same immutable snapshot";
    ASSERT_EQ((*first)->parts().size(), 1u);
    EXPECT_EQ((*first)->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);

    loader.clearCache();
    const auto after_clear = loader.loadAssembly(path);
    ASSERT_TRUE(after_clear);
    EXPECT_NE(first->get(), after_clear->get());
    std::error_code ec;
    std::filesystem::remove(path, ec);
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, LoadAssemblyRefusesMissingOrUnknownSources)
{
    BrepLoader loader;
    auto unknown = loader.loadAssembly("part.txt");
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error(), hasBackend() ? IoError::Unsupported : IoError::Unsupported);

    auto missing = loader.loadAssembly("vn_no_such_assembly.step");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error(), hasBackend() ? IoError::NotFound : IoError::Unsupported);

    std::istringstream garbage("this is not a step assembly");
    auto               invalid = loader.loadAssembly(garbage, BrepFormat::Step);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error(), hasBackend() ? IoError::InvalidData : IoError::Unsupported);
}

TEST(AssemblyLoadTest, StepAssemblyExportPreservesSharedPartDefinitionsNamesAndTransforms)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const vn::sptr<const Assembly> assembly = sharedPartAssembly();
    ASSERT_NE(assembly.get(), nullptr);

    std::ostringstream step;
    ASSERT_EQ(BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step), IoError::Ok);

    std::istringstream input(step.str());
    BrepLoader         loader;
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the exported shared-part assembly should read back";
    const vn::sptr<const Assembly> loaded = *result;
    ASSERT_NE(loaded.get(), nullptr);
    EXPECT_EQ(loaded->parts().size(), 1u);
    ASSERT_NE(loaded->parts()[0].get(), nullptr);
    EXPECT_EQ(loaded->parts()[0]->name().as_std_str(), std::string("shared_part"));
    ASSERT_EQ(loaded->parts()[0]->bodies().size(), 1u);
    EXPECT_EQ(loaded->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 6u);

    const vn::rptr<const AssemblyDefinition> root = loaded->definition(loaded->root());
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->name().as_std_str(), std::string("assembly"));
    ASSERT_EQ(root->occurrences().size(), 2u);
    bool saw_first = false;
    bool saw_second = false;
    bool saw_ten = false;
    bool saw_twenty = false;
    for (const Occurrence& occurrence : root->occurrences()) {
        ASSERT_TRUE(occurrence.placesPart());
        EXPECT_EQ(*occurrence.part(), loaded->parts()[0]->id());
        saw_first = saw_first || occurrence.name.as_std_str() == "first";
        saw_second = saw_second || occurrence.name.as_std_str() == "second";
        saw_ten = saw_ten || occurrence.transform.element(0u, 3u) == 10.0;
        saw_twenty = saw_twenty || occurrence.transform.element(0u, 3u) == 20.0;
    }
    EXPECT_TRUE(saw_first);
    EXPECT_TRUE(saw_second);
    EXPECT_TRUE(saw_ten);
    EXPECT_TRUE(saw_twenty);
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, StepAssemblyExportPreservesSharedSubassembliesAndMultipleBodies)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const vn::sptr<const Body> first_body  = boxBody(BodyId(1u), u8"body one");
    const vn::sptr<const Body> second_body = boxBody(BodyId(2u), u8"body two");
    ASSERT_NE(first_body, nullptr);
    ASSERT_NE(second_body, nullptr);
    const auto part = vn::make_shared<Part>(
      PartId(1u), vn::String(u8"leaf_part"),
      std::vector<vn::sptr<const Body>>{ first_body, second_body });

    Occurrence leaf;
    leaf.id     = OccurrenceId(4u);
    leaf.name   = vn::String(u8"leaf");
    leaf.target = part->id();
    const auto sub = vn::make_shared<AssemblyDefinition>(
      AssemblyId(2u), vn::String(u8"subassembly"), std::vector<Occurrence>{ leaf });

    std::vector<Occurrence> root_occurrences(2u);
    root_occurrences[0].id     = OccurrenceId(1u);
    root_occurrences[0].name   = vn::String(u8"left");
    root_occurrences[0].target = sub->id();
    root_occurrences[1].id     = OccurrenceId(2u);
    root_occurrences[1].name   = vn::String(u8"right");
    root_occurrences[1].target = sub->id();
    root_occurrences[1].transform.element(0u, 3u) = 10.0;
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"assembly"), std::move(root_occurrences));

    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root, sub };
    const auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    std::ostringstream step;
    ASSERT_EQ(BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step), IoError::Ok);

    std::istringstream input(step.str());
    BrepLoader         loader;
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the exported shared-subassembly graph should read back";
    const vn::sptr<const Assembly> loaded = *result;
    ASSERT_NE(loaded.get(), nullptr);
    EXPECT_EQ(loaded->parts().size(), 1u);
    EXPECT_EQ(loaded->definitions().size(), 2u) << "root and one shared subassembly definition, not two copies";
    ASSERT_EQ(loaded->parts()[0]->bodies().size(), 2u);
    EXPECT_EQ(loaded->parts()[0]->name().as_std_str(), std::string("leaf_part"));

    const vn::rptr<const AssemblyDefinition> loaded_root = loaded->definition(loaded->root());
    ASSERT_NE(loaded_root, nullptr);
    EXPECT_EQ(loaded_root->name().as_std_str(), std::string("assembly"));
    ASSERT_EQ(loaded_root->occurrences().size(), 2u);
    const std::optional<AssemblyId> sub_id = loaded_root->occurrences()[0].assembly();
    ASSERT_TRUE(sub_id.has_value());
    const vn::rptr<const AssemblyDefinition> loaded_sub = loaded->definition(*sub_id);
    ASSERT_NE(loaded_sub, nullptr);
    EXPECT_EQ(loaded_sub->name().as_std_str(), std::string("subassembly"));
    EXPECT_EQ(loaded_root->occurrences()[1].assembly(), loaded_sub->id());
    ASSERT_EQ(loaded_sub->occurrences().size(), 1u);
    EXPECT_EQ(loaded_sub->occurrences()[0].name.as_std_str(), std::string("leaf"));
    ASSERT_TRUE(loaded_sub->occurrences()[0].placesPart());
    EXPECT_EQ(*loaded_sub->occurrences()[0].part(), loaded->parts()[0]->id());
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, StepAssemblyExportPreservesUtf8Names)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    // XCAF stores names as UTF-16; the source keeps UTF-8 and the STEP read/write path must carry both BMP and
    // non-BMP names through without local-8-bit transcoding.
    const vn::sptr<const Body> body = boxBody(BodyId(1u), u8"box body");
    ASSERT_NE(body, nullptr);
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String(u8"零件_🚀"),
                                            std::vector<vn::sptr<const Body>>{ body });
    std::vector<Occurrence> occurrences(2u);
    occurrences[0].id     = OccurrenceId(1u);
    occurrences[0].name   = vn::String(u8"实例一");
    occurrences[0].target = part->id();
    occurrences[0].transform.element(0u, 3u) = 10.0;
    occurrences[1].id     = OccurrenceId(2u);
    occurrences[1].name   = vn::String(u8"instance-β");
    occurrences[1].target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"总装"), std::move(occurrences));
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    std::ostringstream step;
    ASSERT_EQ(BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step), IoError::Ok);
    ASSERT_FALSE(step.str().empty());

    std::istringstream input(step.str());
    BrepLoader         loader;
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the UTF-8-named assembly should read back";
    const vn::sptr<const Assembly> loaded = *result;
    ASSERT_NE(loaded.get(), nullptr);
    ASSERT_EQ(loaded->parts().size(), 1u);
    EXPECT_EQ(loaded->parts()[0]->name().as_std_str(), vn::String(u8"零件_🚀").as_std_str());
    const vn::rptr<const AssemblyDefinition> loaded_root = loaded->definition(loaded->root());
    ASSERT_NE(loaded_root, nullptr);
    EXPECT_EQ(loaded_root->name().as_std_str(), vn::String(u8"总装").as_std_str());
    ASSERT_EQ(loaded_root->occurrences().size(), 2u);
    EXPECT_EQ(loaded_root->occurrences()[0].name.as_std_str(), vn::String(u8"实例一").as_std_str());
    EXPECT_EQ(loaded_root->occurrences()[1].name.as_std_str(), vn::String(u8"instance-β").as_std_str());
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, StepAssemblyReadDecodesUnicodeControlDirectives)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    // STEP files from other CAD tools spell non-ASCII product names with ISO 10303-21 \X2\ UTF-16 control
    // directives; the UTF-8 read code page must still decode those directives into the same Unicode names.
    const vn::sptr<const Body> body = boxBody(BodyId(1u), u8"box body");
    ASSERT_NE(body, nullptr);
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String(u8"ZZPARTZZ"),
                                            std::vector<vn::sptr<const Body>>{ body });
    Occurrence occurrence;
    occurrence.id     = OccurrenceId(1u);
    occurrence.name   = vn::String(u8"ZZOCCZZ");
    occurrence.target = part->id();
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"ZZROOTZZ"), std::vector<Occurrence>{ occurrence });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    const auto assembly = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));

    std::ostringstream step;
    ASSERT_EQ(BrepExporter().exportAssembly(*assembly, BrepFormat::Step, step), IoError::Ok);
    const auto replace_all = [](std::string text, const std::string& from, const std::string& to) {
        for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
            text.replace(at, from.size(), to);
        }
        return text;
    };
    std::string bytes = replace_all(step.str(), "ZZPARTZZ", "\\X2\\96F64EF6\\X0\\"); // 零件
    bytes             = replace_all(bytes, "ZZOCCZZ", "\\X2\\5B9E4F8B\\X0\\");      // 实例
    bytes             = replace_all(bytes, "ZZROOTZZ", "\\X2\\603B88C5\\X0\\");     // 总装
    EXPECT_EQ(bytes.find("ZZPARTZZ"), std::string::npos) << "the placeholder should have been encoded";

    std::istringstream input(bytes);
    BrepLoader         loader;
    const auto         result = loader.loadAssembly(input, BrepFormat::Step);
    ASSERT_TRUE(result) << "the directive-encoded names should read back";
    const vn::sptr<const Assembly> loaded = *result;
    ASSERT_NE(loaded.get(), nullptr);
    EXPECT_EQ(loaded->parts()[0]->name().as_std_str(), vn::String(u8"零件").as_std_str());
    const vn::rptr<const AssemblyDefinition> loaded_root = loaded->definition(loaded->root());
    ASSERT_NE(loaded_root, nullptr);
    EXPECT_EQ(loaded_root->name().as_std_str(), vn::String(u8"总装").as_std_str());
    ASSERT_EQ(loaded_root->occurrences().size(), 1u);
    EXPECT_EQ(loaded_root->occurrences()[0].name.as_std_str(), vn::String(u8"实例").as_std_str());
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, ExportedEditedAssemblyReloadsTheEditedBody)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    const vn::sptr<const Assembly> assembly = sharedPartAssembly();
    ASSERT_NE(assembly.get(), nullptr);
    const vn::brep::ElementId removed = assembly->parts()[0]->bodies()[0]->topology().element(
      vn::brep::ElementKind::Face, 0u);
    const vn::brep::EditResult edited =
      vn::brep::deleteFaces(*assembly->parts()[0]->bodies()[0], std::span<const vn::brep::ElementId>(&removed, 1u));
    ASSERT_TRUE(edited.ok) << edited.reason.as_std_str();
    ASSERT_NE(edited.body.get(), nullptr);

    AssemblyEdit edit(*assembly);
    edit.replaceBody(assembly->parts()[0]->id(), assembly->parts()[0]->bodies()[0]->id(), edited.body);
    const AssemblyEdit::CommitResult committed = edit.commit();
    ASSERT_TRUE(committed.ok) << committed.reason.as_std_str();
    ASSERT_NE(committed.assembly.get(), nullptr);

    const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "vine_brep_assembly_export_test.step";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    ASSERT_EQ(BrepExporter().exportAssembly(*committed.assembly, BrepFormat::Step, path), IoError::Ok);
    ASSERT_TRUE(std::filesystem::exists(path));

    BrepLoader loader;
    const auto loaded = loader.loadAssembly(path);
    ASSERT_TRUE(loaded) << "the exported edited assembly should read from its file";
    EXPECT_EQ((*loaded)->parts().size(), 1u);
    ASSERT_EQ((*loaded)->parts()[0]->bodies().size(), 1u);
    EXPECT_EQ((*loaded)->parts()[0]->bodies()[0]->topology().elementCount(vn::brep::ElementKind::Face), 5u);
    std::filesystem::remove(path, ignored);
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}

TEST(AssemblyLoadTest, AssemblyExportRefusesInvalidInputsAndNonProductFormats)
{
    if (!hasBackend()) {
        GTEST_SKIP() << "a STEP write needs the backend";
    }
#if defined(VN_BREPIO_HAS_OCCT)
    BrepExporter       exporter;
    std::ostringstream out;

    const Assembly empty;
    EXPECT_EQ(exporter.exportAssembly(empty, BrepFormat::Step, out), IoError::InvalidData);
    EXPECT_TRUE(out.str().empty()) << "a refused write leaves no partial document";

    const vn::sptr<const Assembly> assembly = sharedPartAssembly();
    ASSERT_NE(assembly.get(), nullptr);
    EXPECT_EQ(exporter.exportAssembly(*assembly, BrepFormat::Iges, out), IoError::Unsupported);
    EXPECT_EQ(exporter.exportAssembly(*assembly, BrepFormat::Brep, out), IoError::Unsupported);
    EXPECT_EQ(exporter.exportAssembly(*assembly, BrepFormat::Unknown, out), IoError::Unsupported);

    const vn::sptr<const Body> body = boxBody(BodyId(1u), u8"box");
    ASSERT_NE(body, nullptr);
    const auto part = vn::make_shared<Part>(PartId(1u), vn::String(u8"part"),
                                            std::vector<vn::sptr<const Body>>{ body });
    Occurrence occurrence;
    occurrence.id     = OccurrenceId(1u);
    occurrence.name   = vn::String(u8"instance");
    occurrence.target = part->id();
    occurrence.transform.element(3u, 0u) = 1.0; // not an affine placement
    const auto root = vn::make_shared<AssemblyDefinition>(
      AssemblyId(1u), vn::String(u8"root"), std::vector<Occurrence>{ occurrence });
    std::vector<vn::sptr<const Part>> parts{ part };
    std::vector<vn::sptr<const AssemblyDefinition>> definitions{ root };
    const auto bad_transform = vn::make_shared<Assembly>(root->id(), std::move(definitions), std::move(parts));
    out.str({});
    EXPECT_EQ(exporter.exportAssembly(*bad_transform, BrepFormat::Step, out), IoError::InvalidData);
    EXPECT_TRUE(out.str().empty());
#else
    GTEST_SKIP() << "the fixture writes STEP through XCAF";
#endif
}
