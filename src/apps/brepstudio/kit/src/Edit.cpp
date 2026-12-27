#include <brepstudio/kit/Editing.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>

#include <vine/progress/ProgressScope.hpp>

namespace brepstudio::kit
{

namespace
{

/// Share of an edit call's scale the body edit owns; the paired projection owns the rest.
constexpr double kEditShare = 0.2;

/// The one sentence a cancelled kit operation reports: the stop is the fact, not a broken input.
constexpr const char kCancelledMessage[] = "the operation was cancelled";

template <typename Edit>
AssemblyEditResult editAssembly(const vn::brep::Assembly& assembly, const vn::brep::PartId part,
                                const vn::brep::BodyId body, const vn::brep::TessellationOptions& options,
                                vn::brep::TessellationCache* cache, vn::progress::ProgressRange progress,
                                Edit&& edit)
{
    AssemblyEditResult result;
    result.part          = part;
    result.body          = body;
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledMessage);
        return result;
    }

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

    vn::brep::EditResult edited = edit(*source_body, scope.next(kEditShare));
    result.elements             = std::move(edited.elements);
    if (!edited.ok) {
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledMessage);
        }
        else {
            result.reason = std::move(edited.reason);
        }
        return result;
    }
    if (!edited.changed || edited.body == nullptr) {
        result.ok      = true;
        result.changed = false;
        return result;
    }
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledMessage);
        return result;
    }

    vn::brep::AssemblyEdit edit_transaction(assembly);
    edit_transaction.replaceBody(part, body, edited.body);
    vn::brep::AssemblyEdit::CommitResult committed = edit_transaction.commit();
    if (!committed.ok || !committed.changed || committed.assembly == nullptr) {
        result.reason = committed.reason.empty()
                          ? vn::String::fromUtf8("the edit produced no new assembly snapshot")
                          : std::move(committed.reason);
        return result;
    }
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledMessage);
        return result;
    }

    auto display = vn::brep::tessellateToAssembly(*committed.assembly, options, cache, scope.next(1.0 - kEditShare));
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledMessage);
        return result;
    }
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

} // namespace

AssemblyEditResult deleteFacesInAssembly(const vn::brep::Assembly& assembly,
                                          const vn::brep::PartId part,
                                          const vn::brep::BodyId body,
                                          const std::span<const vn::brep::ElementId> face_ids,
                                          const vn::brep::TessellationOptions& options,
                                          vn::brep::TessellationCache* cache)
{
    return deleteFacesInAssembly(assembly, part, body, face_ids, options, cache, {});
}

AssemblyEditResult deleteFacesInAssembly(const vn::brep::Assembly& assembly,
                                          const vn::brep::PartId part,
                                          const vn::brep::BodyId body,
                                          const std::span<const vn::brep::ElementId> face_ids,
                                          const vn::brep::TessellationOptions& options,
                                          vn::brep::TessellationCache* cache,
                                          vn::progress::ProgressRange progress)
{
    return editAssembly(
      assembly, part, body, options, cache, std::move(progress),
      [face_ids](const vn::brep::Body& source_body, vn::progress::ProgressRange edit_progress) {
          return vn::brep::deleteFaces(source_body, face_ids, std::move(edit_progress));
      });
}

AssemblyEditResult offsetFaceInAssembly(const vn::brep::Assembly& assembly,
                                         const vn::brep::PartId part,
                                         const vn::brep::BodyId body,
                                         const vn::brep::ElementId face_id,
                                         const double distance,
                                         const vn::brep::TessellationOptions& options,
                                         vn::brep::TessellationCache* cache,
                                         vn::progress::ProgressRange progress)
{
    return editAssembly(
      assembly, part, body, options, cache, std::move(progress),
      [face_id, distance](const vn::brep::Body& source_body, vn::progress::ProgressRange edit_progress) {
          return vn::brep::offsetFace(source_body, face_id, distance, std::move(edit_progress));
      });
}

} // namespace brepstudio::kit
