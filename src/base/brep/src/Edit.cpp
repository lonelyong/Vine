#include <vine/brep/Edit.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

#include <vine/Format.hpp>
#include <vine/progress/ProgressScope.hpp>

#if defined(VN_BREP_HAS_OCCT)
#    include <BRepAdaptor_Surface.hxx>
#    include <BRepFeat_MakePrism.hxx>
#    include <BRepTools_ReShape.hxx>
#    include <GeomAbs_SurfaceType.hxx>
#    include <ShapeUpgrade_UnifySameDomain.hxx>
#    include <Standard_Failure.hxx>
#    include <TopAbs_Orientation.hxx>
#    include <TopoDS_Face.hxx>
#    include <TopoDS_Shape.hxx>
#    include <gp_Dir.hxx>
#endif

#include "TopologyBuild.hpp"

VN_BREP_NS_BEGIN

ElementMap::ElementMap() = default;

ElementMap::ElementMap(std::vector<std::pair<ElementId, ElementId>> kept,
                               std::vector<ElementId>                        deleted,
                               std::vector<ElementId>                        created)
  : kept_(std::move(kept))
  , deleted_(std::move(deleted))
  , created_(std::move(created))
{
    std::sort(kept_.begin(), kept_.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::sort(deleted_.begin(), deleted_.end());
}

std::span<const std::pair<ElementId, ElementId>> ElementMap::kept() const noexcept
{
    return kept_;
}

std::span<const ElementId> ElementMap::deleted() const noexcept
{
    return deleted_;
}

std::span<const ElementId> ElementMap::created() const noexcept
{
    return created_;
}

std::optional<ElementId> ElementMap::mapped(ElementId old_id) const noexcept
{
    const auto found = std::lower_bound(kept_.begin(), kept_.end(), old_id, [](const auto& pair, ElementId id) {
        return pair.first < id;
    });
    if (found == kept_.end() || found->first != old_id) {
        return std::nullopt;
    }
    return found->second;
}

bool ElementMap::wasDeleted(ElementId old_id) const noexcept
{
    return std::binary_search(deleted_.begin(), deleted_.end(), old_id);
}

namespace
{

constexpr const char kCancelledReason[] = "the operation was cancelled";

} // namespace

EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids)
{
    return deleteFaces(body, face_ids, {});
}

EditResult deleteFaces(const Body& body, std::span<const ElementId> face_ids,
                       vn::progress::ProgressRange progress)
{
    EditResult                     result;
    vn::progress::ProgressScope    scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledReason);
        return result;
    }
    if (face_ids.empty()) {
        result.reason = vn::String::fromUtf8("no face was named");
        return result;
    }
    const vn::rptr<const vn::models::BrepShape> shape_handle = body.shape();
    if (shape_handle == nullptr || !shape_handle->isValid() || shape_handle->shape() == nullptr) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }

#if !defined(VN_BREP_HAS_OCCT)
    result.reason = vn::String::fromUtf8("this build has no B-rep backend");
    return result;
#else
    if (shape_handle->shape()->IsNull()) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }
    try {
        const Topology& topology = body.topology();
        const std::size_t face_count = topology.elementCount(ElementKind::Face);
        std::vector<bool> remove_face(face_count, false);
        std::size_t       selected_count = 0u;
        for (const ElementId id : face_ids) {
            const std::optional<std::uint32_t> ordinal = topology.ordinalOf(ElementKind::Face, id);
            if (!ordinal.has_value()) {
                result.reason = vn::String::fromUtf8("the selected element is not a face of this body revision");
                return result;
            }
            if (!remove_face[*ordinal]) {
                remove_face[*ordinal] = true;
                ++selected_count;
            }
        }
        if (selected_count == face_count) {
            result.reason = vn::String::fromUtf8("deleting every face would leave no geometry");
            return result;
        }

        const TopoDS_Shape&         source_shape = *shape_handle->shape();
        detail::ShapeElementBinding previous;
        vn::String                  binding_reason;
        if (!detail::bindShapeElements(source_shape, topology, previous, binding_reason)) {
            result.reason = std::move(binding_reason);
            return result;
        }

        BRepTools_ReShape reshaper;
        for (std::size_t face_index = 0u; face_index < previous.subshapes.faces.size(); ++face_index) {
            if (remove_face[face_index]) {
                reshaper.Remove(previous.subshapes.faces[face_index]);
            }
        }
        TopoDS_Shape edited_shape = reshaper.Apply(source_shape);
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }
        (void)scope.next(0.7);
        if (edited_shape.IsNull()) {
            result.reason = vn::String::fromUtf8("the backend produced no shape for the face deletion");
            return result;
        }

        std::optional<detail::RebuiltTopology> rebuilt = detail::rebuildTopology(edited_shape, previous);
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }
        if (!rebuilt.has_value()) {
            result.reason = vn::String::fromUtf8("the backend produced no indexable topology for the face deletion");
            return result;
        }
        if (rebuilt->topology.elementCount(ElementKind::Face) == 0u) {
            result.reason = vn::String::fromUtf8("the face deletion would leave no geometry");
            return result;
        }
        for (const ElementId removed_id : face_ids) {
            if (!rebuilt->elements.wasDeleted(removed_id)) {
                result.reason = vn::String::fromUtf8("the backend did not remove the selected face");
                return result;
            }
        }
        (void)scope.next(0.3);

        auto edited_shape_handle = vn::make_shared<vn::models::BrepShape>();
        edited_shape_handle->setName(shape_handle->name());
        edited_shape_handle->setRevision(shape_handle->revision() + 1u);
        edited_shape_handle->setShape(std::make_shared<const TopoDS_Shape>(std::move(edited_shape)));

        result.body = vn::make_shared<Body>(
          body.id(), body.name(), vn::sptr<const vn::models::BrepShape>(edited_shape_handle),
          std::move(rebuilt->topology));
        result.elements = std::move(rebuilt->elements);
        result.ok       = true;
        result.changed  = true;
        return result;
    }
    catch (const Standard_Failure&) {
        result.reason = vn::String::fromUtf8("the backend refused the face deletion");
        return result;
    }
    catch (const std::exception&) {
        result.reason = vn::String::fromUtf8("the face deletion failed");
        return result;
    }
#endif
}

EditResult offsetFace(const Body& body, const ElementId face_id, const double distance)
{
    return offsetFace(body, face_id, distance, {});
}

EditResult offsetFace(const Body& body, const ElementId face_id, const double distance,
                      vn::progress::ProgressRange progress)
{
    EditResult                  result;
    vn::progress::ProgressScope scope(std::move(progress), {}, 1.0);
    if (scope.isCancelled()) {
        result.reason = vn::String::fromUtf8(kCancelledReason);
        return result;
    }
    if (!std::isfinite(distance)) {
        result.reason = vn::String::fromUtf8("the offset distance must be finite");
        return result;
    }
    const vn::rptr<const vn::models::BrepShape> shape_handle = body.shape();
    if (shape_handle == nullptr || !shape_handle->isValid() || shape_handle->shape() == nullptr) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }

#if !defined(VN_BREP_HAS_OCCT)
    result.reason = vn::String::fromUtf8("this build has no B-rep backend");
    return result;
#else
    if (shape_handle->shape()->IsNull()) {
        result.reason = vn::String::fromUtf8("the body has no B-rep shape");
        return result;
    }
    try {
        const Topology& topology = body.topology();
        const std::optional<std::uint32_t> ordinal = topology.ordinalOf(ElementKind::Face, face_id);
        if (!ordinal.has_value()) {
            result.reason = vn::String::fromUtf8("the selected element is not a face of this body revision");
            return result;
        }
        if (distance == 0.0) {
            result.ok      = true;
            result.changed = false;
            return result;
        }

        const TopoDS_Shape&         source_shape = *shape_handle->shape();
        detail::ShapeElementBinding previous;
        vn::String                  binding_reason;
        if (!detail::bindShapeElements(source_shape, topology, previous, binding_reason)) {
            result.reason = std::move(binding_reason);
            return result;
        }
        if (*ordinal >= previous.subshapes.faces.size()) {
            result.reason = vn::String::fromUtf8("the body topology does not match its shape");
            return result;
        }

        const TopoDS_Face& face = previous.subshapes.faces[*ordinal];
        BRepAdaptor_Surface surface(face);
        if (surface.GetType() != GeomAbs_Plane) {
            result.reason = vn::String::fromUtf8("the face offset supports only a planar face");
            return result;
        }
        gp_Dir outward = surface.Plane().Axis().Direction();
        if (face.Orientation() == TopAbs_REVERSED) {
            outward.Reverse();
        }

        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }
        TopoDS_Shape edited_shape;
        try {
            const int fuse = distance > 0.0 ? 1 : 0;
            BRepFeat_MakePrism prism(source_shape, face, face, outward, fuse, true);
            prism.Perform(distance);
            if (!prism.IsDone()) {
                result.reason = vn::String::fromUtf8("the backend refused the face offset");
                return result;
            }
            edited_shape = prism.Shape();
        }
        catch (const Standard_Failure&) {
            result.reason = vn::String::fromUtf8("the backend refused the face offset");
            return result;
        }
        if (edited_shape.IsNull()) {
            result.reason = vn::String::fromUtf8("the backend produced no shape for the face offset");
            return result;
        }
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }
        // The feature prism may split adjacent faces at the new face boundary; merging same-domain faces keeps the
        // result a clean box-like solid while the element map below still reports the backend's identity truthfully.
        ShapeUpgrade_UnifySameDomain unify(edited_shape, true, true, false);
        unify.Build();
        if (!unify.Shape().IsNull()) {
            edited_shape = unify.Shape();
        }
        (void)scope.next(0.7);
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }

        std::optional<detail::RebuiltTopology> rebuilt = detail::rebuildTopology(edited_shape, previous);
        if (scope.isCancelled()) {
            result.reason = vn::String::fromUtf8(kCancelledReason);
            return result;
        }
        if (!rebuilt.has_value() || rebuilt->topology.elementCount(ElementKind::Face) == 0u) {
            result.reason = vn::String::fromUtf8("the backend produced no indexable topology for the face offset");
            return result;
        }
        (void)scope.next(0.3);

        auto edited_shape_handle = vn::make_shared<vn::models::BrepShape>();
        edited_shape_handle->setName(shape_handle->name());
        edited_shape_handle->setRevision(shape_handle->revision() + 1u);
        edited_shape_handle->setShape(std::make_shared<const TopoDS_Shape>(std::move(edited_shape)));

        result.body = vn::make_shared<Body>(
          body.id(), body.name(), vn::sptr<const vn::models::BrepShape>(edited_shape_handle),
          std::move(rebuilt->topology));
        result.elements = std::move(rebuilt->elements);
        result.ok       = true;
        result.changed  = true;
        return result;
    }
    catch (const Standard_Failure&) {
        result.reason = vn::String::fromUtf8("the backend refused the face offset");
        return result;
    }
    catch (const std::exception&) {
        result.reason = vn::String::fromUtf8("the face offset failed");
        return result;
    }
#endif
}

struct AssemblyEdit::Impl {
    enum class Kind {
        ReplaceBody,
        SetPart,
        RemovePart,
        SetDefinition,
        RemoveDefinition,
        SetRoot,
    };

    struct Operation {
        Kind                               kind{ Kind::SetRoot };
        PartId                             part;
        BodyId                             body;
        AssemblyId                         assembly;
        vn::sptr<const Body>               body_revision;
        vn::sptr<const Part>               part_definition;
        vn::sptr<const AssemblyDefinition> definition;
    };

    Assembly              base;
    std::vector<Operation> operations;
};

AssemblyEdit::AssemblyEdit(const Assembly& base)
  : impl_(std::make_unique<Impl>())
{
    impl_->base = base;
}

AssemblyEdit::~AssemblyEdit() = default;

AssemblyEdit::AssemblyEdit(AssemblyEdit&& other) noexcept = default;

AssemblyEdit& AssemblyEdit::operator=(AssemblyEdit&& other) noexcept = default;

void AssemblyEdit::replaceBody(PartId part, BodyId body, vn::sptr<const Body> revision)
{
    Impl::Operation operation;
    operation.kind          = Impl::Kind::ReplaceBody;
    operation.part          = part;
    operation.body          = body;
    operation.body_revision = std::move(revision);
    impl_->operations.push_back(std::move(operation));
}

void AssemblyEdit::setPart(vn::sptr<const Part> part)
{
    Impl::Operation operation;
    operation.kind            = Impl::Kind::SetPart;
    operation.part_definition = std::move(part);
    impl_->operations.push_back(std::move(operation));
}

void AssemblyEdit::removePart(PartId part)
{
    Impl::Operation operation;
    operation.kind = Impl::Kind::RemovePart;
    operation.part = part;
    impl_->operations.push_back(std::move(operation));
}

void AssemblyEdit::setDefinition(vn::sptr<const AssemblyDefinition> definition)
{
    Impl::Operation operation;
    operation.kind       = Impl::Kind::SetDefinition;
    operation.definition = std::move(definition);
    impl_->operations.push_back(std::move(operation));
}

void AssemblyEdit::removeDefinition(AssemblyId definition)
{
    Impl::Operation operation;
    operation.kind     = Impl::Kind::RemoveDefinition;
    operation.assembly = definition;
    impl_->operations.push_back(std::move(operation));
}

void AssemblyEdit::setRoot(AssemblyId root)
{
    Impl::Operation operation;
    operation.kind     = Impl::Kind::SetRoot;
    operation.assembly = root;
    impl_->operations.push_back(std::move(operation));
}

AssemblyEdit::CommitResult AssemblyEdit::commit() const
{
    CommitResult result;
    if (impl_ == nullptr) {
        result.reason = vn::String::fromUtf8("the assembly edit has no state");
        return result;
    }

    if (const vn::String problem = validateAssembly(impl_->base); !problem.empty()) {
        result.reason = vn::format(u8"the base assembly is invalid: {}", problem);
        return result;
    }
    if (impl_->operations.empty()) {
        result.ok      = true;
        result.changed = false;
        return result;
    }

    struct PartDraft {
        vn::sptr<const Part>                  definition;
        std::map<BodyId, vn::sptr<const Body>> replacements;
        bool                                  removed{ false };
    };

    std::map<PartId, PartDraft> parts;
    for (const vn::sptr<const Part>& part : impl_->base.parts()) {
        parts.emplace(part->id(), PartDraft{ part, {}, false });
    }
    std::map<AssemblyId, vn::sptr<const AssemblyDefinition>> definitions;
    for (const vn::sptr<const AssemblyDefinition>& definition : impl_->base.definitions()) {
        definitions.emplace(definition->id(), definition);
    }
    AssemblyId root = impl_->base.root();

    for (const Impl::Operation& operation : impl_->operations) {
        switch (operation.kind) {
        case Impl::Kind::ReplaceBody: {
            const auto found = parts.find(operation.part);
            if (found == parts.end() || found->second.removed || found->second.definition == nullptr) {
                result.reason = vn::String::fromUtf8("the part definition is not in this assembly");
                return result;
            }
            if (operation.body_revision == nullptr) {
                result.reason = vn::String::fromUtf8("the replacement body revision is null");
                return result;
            }
            if (!operation.body_revision->id().isValid() || operation.body_revision->id() != operation.body) {
                result.reason = vn::String::fromUtf8("the replacement body revision does not carry the edited body id");
                return result;
            }
            if (found->second.definition->body(operation.body) == nullptr) {
                result.reason = vn::String::fromUtf8("the body is not in this part definition");
                return result;
            }
            found->second.replacements[operation.body] = operation.body_revision;
            break;
        }
        case Impl::Kind::SetPart: {
            if (operation.part_definition == nullptr) {
                result.reason = vn::String::fromUtf8("the part definition is null");
                return result;
            }
            if (!operation.part_definition->id().isValid()) {
                result.reason = vn::String::fromUtf8("the part definition has an invalid id");
                return result;
            }
            PartDraft draft;
            draft.definition = operation.part_definition;
            parts.insert_or_assign(operation.part_definition->id(), std::move(draft));
            break;
        }
        case Impl::Kind::RemovePart: {
            const auto found = parts.find(operation.part);
            if (found == parts.end() || found->second.removed) {
                result.reason = vn::String::fromUtf8("the part definition is not in this assembly");
                return result;
            }
            found->second.removed = true;
            found->second.replacements.clear();
            break;
        }
        case Impl::Kind::SetDefinition: {
            if (operation.definition == nullptr) {
                result.reason = vn::String::fromUtf8("the assembly definition is null");
                return result;
            }
            if (!operation.definition->id().isValid()) {
                result.reason = vn::String::fromUtf8("the assembly definition has an invalid id");
                return result;
            }
            definitions.insert_or_assign(operation.definition->id(), operation.definition);
            break;
        }
        case Impl::Kind::RemoveDefinition: {
            const auto found = definitions.find(operation.assembly);
            if (found == definitions.end()) {
                result.reason = vn::String::fromUtf8("the assembly definition is not in this assembly");
                return result;
            }
            definitions.erase(found);
            break;
        }
        case Impl::Kind::SetRoot: {
            if (!operation.assembly.isValid()) {
                result.reason = vn::String::fromUtf8("the root assembly definition id is invalid");
                return result;
            }
            root = operation.assembly;
            break;
        }
        }
    }

    std::vector<vn::sptr<const Part>> edited_parts;
    edited_parts.reserve(parts.size());
    for (const auto& entry : parts) {
        const PartDraft& draft = entry.second;
        if (draft.removed) {
            continue;
        }
        if (draft.replacements.empty()) {
            edited_parts.push_back(draft.definition);
            continue;
        }
        std::vector<vn::sptr<const Body>> bodies(draft.definition->bodies().begin(), draft.definition->bodies().end());
        for (const auto& [body_id, revision] : draft.replacements) {
            const auto found = std::find_if(bodies.begin(), bodies.end(), [body_id](const vn::sptr<const Body>& body) {
                return body != nullptr && body->id() == body_id;
            });
            if (found == bodies.end()) {
                result.reason = vn::String::fromUtf8("the body is not in this part definition");
                return result;
            }
            *found = revision;
        }
        edited_parts.push_back(vn::make_shared<Part>(draft.definition->id(), draft.definition->name(), std::move(bodies)));
    }

    std::vector<vn::sptr<const AssemblyDefinition>> edited_definitions;
    edited_definitions.reserve(definitions.size());
    for (const auto& entry : definitions) {
        edited_definitions.push_back(entry.second);
    }

    auto edited = vn::make_shared<Assembly>(root, std::move(edited_definitions), std::move(edited_parts));
    if (const vn::String problem = validateAssembly(*edited); !problem.empty()) {
        result.reason = vn::format(u8"the edited assembly is invalid: {}", problem);
        return result;
    }

    result.ok       = true;
    result.changed  = true;
    result.assembly = std::move(edited);
    return result;
}

VN_BREP_NS_END
