#include <brepstudio/kit/Editing.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace brepstudio::kit
{

AssemblyEditResult deleteFacesInAssembly(const vn::brep::Assembly& assembly,
                                          const vn::brep::PartId part,
                                          const vn::brep::BodyId body,
                                          const std::span<const vn::brep::ElementId> face_ids,
                                          const vn::brep::TessellationOptions& options,
                                          vn::brep::TessellationCache* cache)
{
    AssemblyEditResult result;
    result.part = part;
    result.body = body;

    const vn::rptr<const vn::brep::Part> source_part = assembly.part(part);
    if (source_part == nullptr) {
        result.reason = vn::String::fromUtf8("the part definition is not in this assembly");
        return result;
    }
    const vn::rptr<const vn::brep::Body> source_body = source_part->body(body);
    if (source_body == nullptr) {
        result.reason = vn::String::fromUtf8("the body is not in this part definition");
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

    vn::brep::AssemblyEdit edit(assembly);
    edit.replaceBody(part, body, edited.body);
    vn::brep::AssemblyEdit::CommitResult committed = edit.commit();
    if (!committed.ok || !committed.changed || committed.assembly == nullptr) {
        result.reason = committed.reason.empty()
                          ? vn::String::fromUtf8("the edit produced no new assembly snapshot")
                          : std::move(committed.reason);
        return result;
    }

    auto display = vn::brep::tessellateToAssembly(*committed.assembly, options, cache);
    if (display == nullptr) {
        result.reason = vn::String::fromUtf8("the edited assembly produced no drawable B-rep geometry");
        return result;
    }
    if (!display->matches(*committed.assembly)) {
        result.reason = vn::String::fromUtf8("the edited assembly projection does not match its source snapshot");
        return result;
    }

    result.assembly = std::move(committed.assembly);
    result.display  = std::move(display);
    result.ok       = true;
    result.changed  = true;
    return result;
}

} // namespace brepstudio::kit
