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
using vn::brep::Body;
using vn::brep::BodyId;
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
