#include <cstdio>
#include <filesystem>

#include <vine/Ptr.hpp>
#include <vine/brep/Construction.hpp>
#include <vine/brepio/BrepExporter.hpp>
#include <vine/brepio/BrepFormat.hpp>
#include <vine/io/IoError.hpp>
#include <vine/models/Box.hpp>
#include <vine/models/BrepShape.hpp>

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: BrepStepFixture <output.step>\n");
        return 2;
    }
    const std::filesystem::path            output(argv[1]);
    vn::models::Box                        box(2.0f, 2.0f, 2.0f);
    const vn::sptr<vn::models::BrepShape>  shape = vn::brep::makeBrep(box);
    if (shape == nullptr) {
        std::fprintf(stderr, "BrepStepFixture: no B-rep backend\n");
        return 77;
    }
    vn::brepio::BrepExporter exporter;
    const vn::io::IoError    error = exporter.exportAs(*shape, vn::brepio::BrepFormat::Step, output);
    if (error != vn::io::IoError::Ok) {
        std::fprintf(stderr, "BrepStepFixture: STEP write failed (%s)\n", vn::io::ioErrorName(error));
        return 1;
    }
    return 0;
}
