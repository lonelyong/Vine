#include <brepstudio/kit/Editing.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace brepstudio::kit
{

AssemblyEditResult deleteFacesInAssembly(const vn::brep::Assembly& assembly,
                                          const std::uint32_t part,
                                          const std::uint32_t body,
                                          const std::span<const vn::brep::ElementId> face_ids,
                                          const vn::brep::TessellationOptions& options,
                                          vn::brep::TessellationCache* cache)
{
    AssemblyEditResult result;
    result.part = part;
    result.body = body;

    if (part >= assembly.parts().size()) {
        result.reason = vn::String::fromUtf8("the part definition is not in this assembly");
        return result;
    }
    const vn::sptr<const vn::brep::Part>& source_part = assembly.parts()[part];
    if (source_part == nullptr || body >= source_part->bodies().size()) {
        result.reason = vn::String::fromUtf8("the body is not in this part definition");
        return result;
    }
    const vn::sptr<const vn::brep::Body>& source_body = source_part->bodies()[body];
    if (source_body == nullptr) {
        result.reason = vn::String::fromUtf8("the body revision is empty");
        return result;
    }

    vn::brep::EditResult edited = vn::brep::deleteFaces(*source_body, face_ids);
    result.elements             = std::move(edited.elements);
    if (!edited.ok) {
        result.reason = std::move(edited.reason);
        return result;
    }
    if (!edited.changed || edited.body == nullptr) {
        result.ok      = true;
        result.changed = false;
        return result;
    }

    const std::span<const vn::sptr<const vn::brep::Body>> source_bodies = source_part->bodies();
    std::vector<vn::sptr<const vn::brep::Body>>            bodies(source_bodies.begin(), source_bodies.end());
    bodies[body] = edited.body;
    auto edited_part = vn::make_shared<vn::brep::Part>(source_part->name(), std::move(bodies));

    std::vector<vn::sptr<const vn::brep::Part>> parts = assembly.parts();
    parts[part]                                       = std::move(edited_part);

    auto edited_assembly = vn::make_shared<vn::brep::Assembly>(assembly.root(), assembly.nodes(), std::move(parts));
    auto display         = vn::brep::tessellateToAssembly(*edited_assembly, options, cache);
    if (display == nullptr) {
        result.reason = vn::String::fromUtf8("the edited assembly produced no drawable B-rep geometry");
        return result;
    }

    result.assembly = std::move(edited_assembly);
    result.display  = std::move(display);
    result.ok       = true;
    result.changed  = true;
    return result;
}

} // namespace brepstudio::kit
