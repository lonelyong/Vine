#include <vine/brep/Assembly.hpp>

#include <algorithm>
#include <cstdint>
#include <unordered_set>
#include <vector>

#include <vine/Format.hpp>
#include <vine/models/BrepShape.hpp>

#if defined(VN_BREP_HAS_OCCT)
#    include <TopoDS_Shape.hxx>
#endif

VN_BREP_NS_BEGIN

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

    std::vector<std::uint8_t> element_markers;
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
            const auto reject_elements = [&]() {
                return vn::format(u8"part {} body {} has an invalid or duplicate element id",
                                  part->id().value(), body->id().value());
            };
            // Fresh and rebuilt body topologies allocate dense ids from one per-body counter, so a byte marker
            // table checks uniqueness in O(elements) without a hash node per id. The marker starts at the element
            // count and grows only when an edited body left a small gap; a hand-written topology with a sparse/huge
            // id falls back to sorting so a hostile value cannot force a huge allocation.
            constexpr std::size_t kMaxMarkerBytes = 1u << 26;
            std::size_t           marker_limit   = 0u;
            bool                  marker_ready   = total_elements < kMaxMarkerBytes;
            if (marker_ready) {
                marker_limit = total_elements <= (kMaxMarkerBytes - 1024u) / 8u
                                 ? total_elements * 8u + 1024u
                                 : kMaxMarkerBytes;
                element_markers.assign(total_elements + 1u, 0u);
            }
            bool fallback = !marker_ready;
            if (marker_ready) {
                for (const ElementKind kind : kElementKinds) {
                    for (const ElementId id : topology.elements(kind)) {
                        if (!id.isValid()) {
                            return reject_elements();
                        }
                        if (id.value() > marker_limit) {
                            fallback = true;
                            break;
                        }
                        if (id.value() >= element_markers.size()) {
                            element_markers.resize(static_cast<std::size_t>(id.value()) + 1u, 0u);
                        }
                        std::uint8_t& marker = element_markers[static_cast<std::size_t>(id.value())];
                        if (marker != 0u) {
                            return reject_elements();
                        }
                        marker = 1u;
                    }
                    if (fallback) {
                        break;
                    }
                }
            }
            if (fallback) {
                std::vector<ElementId::Value> element_ids;
                element_ids.reserve(total_elements);
                for (const ElementKind kind : kElementKinds) {
                    for (const ElementId id : topology.elements(kind)) {
                        if (!id.isValid()) {
                            return reject_elements();
                        }
                        element_ids.push_back(id.value());
                    }
                }
                std::sort(element_ids.begin(), element_ids.end());
                if (std::adjacent_find(element_ids.begin(), element_ids.end()) != element_ids.end()) {
                    return reject_elements();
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

VN_BREP_NS_END
