#include "SourceValidation.hpp"

#include <cstdint>
#include <unordered_set>
#include <vector>

#include <vine/Format.hpp>
#include <vine/models/BrepShape.hpp>

#if defined(VN_BREP_HAS_OCCT)
#    include <TopoDS_Shape.hxx>
#endif

namespace vn::brep::detail
{

vn::String validateAssembly(const Assembly& assembly)
{
    if (!assembly.root().isValid()) {
        return vn::String::fromUtf8("the assembly has no root definition");
    }

    std::unordered_set<std::uint64_t> definition_ids;
    definition_ids.reserve(assembly.definitions().size());
    for (const vn::sptr<const AssemblyDefinition>& definition : assembly.definitions()) {
        if (definition == nullptr) {
            return vn::String::fromUtf8("the assembly holds a null definition");
        }
        if (!definition->id().isValid()) {
            return vn::String::fromUtf8("an assembly definition has an invalid id");
        }
        if (!definition_ids.insert(definition->id().value()).second) {
            return vn::format(u8"assembly definition {} appears more than once", definition->id().value());
        }
    }
    if (assembly.definition(assembly.root()) == nullptr) {
        return vn::format(u8"the root assembly definition {} is not in the snapshot", assembly.root().value());
    }

    std::unordered_set<std::uint64_t> part_ids;
    part_ids.reserve(assembly.parts().size());
    for (const vn::sptr<const Part>& part : assembly.parts()) {
        if (part == nullptr) {
            return vn::String::fromUtf8("the assembly holds a null part definition");
        }
        if (!part->id().isValid()) {
            return vn::String::fromUtf8("a part definition has an invalid id");
        }
        if (!part_ids.insert(part->id().value()).second) {
            return vn::format(u8"part definition {} appears more than once", part->id().value());
        }
    }

    for (const vn::sptr<const Part>& part : assembly.parts()) {
        if (part->bodies().empty()) {
            return vn::format(u8"part definition {} has no body", part->id().value());
        }
        std::unordered_set<std::uint64_t> body_ids;
        body_ids.reserve(part->bodies().size());
        for (const vn::sptr<const Body>& body : part->bodies()) {
            if (body == nullptr) {
                return vn::format(u8"part definition {} holds a null body", part->id().value());
            }
            if (!body->id().isValid()) {
                return vn::format(u8"part definition {} holds a body with an invalid id", part->id().value());
            }
            if (!body_ids.insert(body->id().value()).second) {
                return vn::format(u8"part definition {} holds body {} more than once", part->id().value(),
                                  body->id().value());
            }

            const vn::rptr<const vn::models::BrepShape> shape = body->shape();
            if (shape == nullptr || !shape->isValid()) {
                return vn::format(u8"part {} body {} has no valid B-rep shape", part->id().value(), body->id().value());
            }
#if defined(VN_BREP_HAS_OCCT)
            if (shape->shape() == nullptr || shape->shape()->IsNull()) {
                return vn::format(u8"part {} body {} has no valid B-rep shape", part->id().value(), body->id().value());
            }
#endif

            const Topology& topology = body->topology();
            if (topology.elementCount(ElementKind::Face) + topology.elementCount(ElementKind::Edge) == 0u) {
                return vn::format(u8"part {} body {} has no topology elements", part->id().value(),
                                  body->id().value());
            }
            std::size_t total_elements = 0u;
            for (const ElementKind kind : kElementKinds) {
                total_elements += topology.elementCount(kind);
            }
            std::unordered_set<std::uint64_t> element_ids;
            element_ids.reserve(total_elements);
            for (const ElementKind kind : kElementKinds) {
                for (const ElementId id : topology.elements(kind)) {
                    if (!id.isValid() || !element_ids.insert(id.value()).second) {
                        return vn::format(u8"part {} body {} has an invalid or duplicate element id",
                                          part->id().value(), body->id().value());
                    }
                }
            }
        }
    }

    for (const vn::sptr<const AssemblyDefinition>& definition : assembly.definitions()) {
        std::unordered_set<std::uint64_t> occurrence_ids;
        occurrence_ids.reserve(definition->occurrences().size());
        for (const Occurrence& occurrence : definition->occurrences()) {
            if (!occurrence.id.isValid()) {
                return vn::format(u8"assembly definition {} holds an occurrence with an invalid id",
                                  definition->id().value());
            }
            if (!occurrence_ids.insert(occurrence.id.value()).second) {
                return vn::format(u8"assembly definition {} holds occurrence {} more than once",
                                  definition->id().value(), occurrence.id.value());
            }
            if (occurrence.placesPart()) {
                const PartId target = *occurrence.part();
                if (!target.isValid()) {
                    return vn::format(u8"assembly definition {} occurrence {} has an invalid part target",
                                      definition->id().value(), occurrence.id.value());
                }
                if (assembly.part(target) == nullptr) {
                    return vn::format(u8"assembly definition {} occurrence {} references missing part {}",
                                      definition->id().value(), occurrence.id.value(), target.value());
                }
            }
            else {
                const AssemblyId target = *occurrence.assembly();
                if (!target.isValid()) {
                    return vn::format(u8"assembly definition {} occurrence {} has an invalid definition target",
                                      definition->id().value(), occurrence.id.value());
                }
                if (assembly.definition(target) == nullptr) {
                    return vn::format(u8"assembly definition {} occurrence {} references missing definition {}",
                                      definition->id().value(), occurrence.id.value(), target.value());
                }
            }
        }
    }

    std::vector<std::uint8_t> visit_state(assembly.definitions().size(), 0u);
    const auto visit = [&](auto&& self, std::size_t definition_index) -> bool {
        if (visit_state[definition_index] == 1u) {
            return false;
        }
        if (visit_state[definition_index] == 2u) {
            return true;
        }
        visit_state[definition_index] = 1u;
        for (const Occurrence& occurrence : assembly.definitions()[definition_index]->occurrences()) {
            if (!occurrence.placesAssembly()) {
                continue;
            }
            const std::optional<std::uint32_t> target = assembly.definitionIndex(*occurrence.assembly());
            if (!target.has_value() || !self(self, *target)) {
                return false;
            }
        }
        visit_state[definition_index] = 2u;
        return true;
    };
    for (std::size_t index = 0u; index < assembly.definitions().size(); ++index) {
        if (!visit(visit, index)) {
            return vn::format(u8"assembly definition {} is part of a definition cycle",
                              assembly.definitions()[index]->id().value());
        }
    }
    return {};
}

} // namespace vn::brep::detail
