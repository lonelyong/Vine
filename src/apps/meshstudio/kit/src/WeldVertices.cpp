#include <meshstudio/kit/Operations.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "MeshEdit.hpp"
#include "OperationDetail.hpp"
#include "OperationProgress.hpp"

namespace meshstudio::kit
{

namespace
{

struct Cell {
    std::int64_t x{ 0 };
    std::int64_t y{ 0 };
    std::int64_t z{ 0 };
    friend bool operator==(const Cell&, const Cell&) = default;
};

struct CellHash {
    std::size_t operator()(const Cell& cell) const noexcept
    {
        std::size_t hash = 1469598103934665603ull;
        for (const std::int64_t value : { cell.x, cell.y, cell.z }) {
            hash ^= static_cast<std::size_t>(value);
            hash *= 1099511628211ull;
        }
        return hash;
    }
};

struct ExactKey {
    std::uint32_t x{ 0 };
    std::uint32_t y{ 0 };
    std::uint32_t z{ 0 };
    friend bool operator==(const ExactKey&, const ExactKey&) = default;
};

struct ExactHash {
    std::size_t operator()(const ExactKey& key) const noexcept
    {
        std::size_t hash = 1469598103934665603ull;
        for (const std::uint32_t value : { key.x, key.y, key.z }) {
            hash ^= static_cast<std::size_t>(value);
            hash *= 1099511628211ull;
        }
        return hash;
    }
};

Cell cellOf(const vn::math::Vec3f& p, const double tolerance) noexcept
{
    const auto axis = [tolerance](const float value) -> std::int64_t {
        double scaled = static_cast<double>(value) / tolerance;
        if (!std::isfinite(scaled)) {
            scaled = scaled > 0.0 ? 1.0e15 : -1.0e15;
        }
        return static_cast<std::int64_t>(std::floor(std::clamp(scaled, -1.0e15, 1.0e15)));
    };
    return Cell{ axis(p.x), axis(p.y), axis(p.z) };
}

bool sameAttributes(const std::span<const vn::math::Vec2f> uv, const bool check_uv,
                    const std::span<const vn::math::Vec4f> colors, const bool check_color, const std::uint32_t a,
                    const std::uint32_t b)
{
    if (check_uv && (uv[a].x != uv[b].x || uv[a].y != uv[b].y)) {
        return false;
    }
    if (check_color && (colors[a].x != colors[b].x || colors[a].y != colors[b].y || colors[a].z != colors[b].z ||
                        colors[a].w != colors[b].w)) {
        return false;
    }
    return true;
}

} // namespace

OperationResult weldVertices(vn::models::Model& model, const WeldOptions& options, vn::progress::ProgressRange progress)
{
    OperationResult result;
    if (!(options.tolerance >= 0.0) || !std::isfinite(options.tolerance)) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the weld tolerance must be finite and non-negative");
        return result;
    }
    const auto valid_seam_mode = [](const WeldSeamMode mode) {
        return mode == WeldSeamMode::Preserve || mode == WeldSeamMode::Merge;
    };
    if (!valid_seam_mode(options.uv_seams) || !valid_seam_mode(options.colour_seams)) {
        result.ok      = false;
        result.changed = false;
        result.message = vn::String(u8"the weld seam mode is not supported");
        return result;
    }
    const bool check_uv    = options.uv_seams == WeldSeamMode::Preserve;
    const bool check_color = options.colour_seams == WeldSeamMode::Preserve;

    std::vector<vn::models::Model::Entry> entries(model.meshes().begin(), model.meshes().end());
    std::size_t                           total_work = 0u;
    for (const vn::models::Model::Entry& entry : entries) {
        const auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr || !detail::faceLayoutOf(*mesh).has_value()) {
            continue;
        }
        const std::size_t corners = mesh->hasIndices() ? mesh->indices().size() : mesh->vertexCount();
        total_work += 2u * mesh->vertexCount() + corners;
    }

    detail::WorkMeter meter(std::move(progress), total_work);
    bool              changed = false;
    for (vn::models::Model::Entry& entry : entries) {
        if (meter.isCancelled()) {
            return detail::cancelledResult();
        }
        auto* mesh = vn::obj_cast<vn::models::Mesh>(entry.mesh.get());
        if (mesh == nullptr) {
            continue;
        }
        const auto layout = detail::faceLayoutOf(*mesh);
        if (!layout.has_value()) {
            continue;
        }
        detail::FaceTopology topology;
        if (!detail::extractFaces(*mesh, *layout, topology)) {
            continue;
        }
        const auto positions   = mesh->positions();
        const auto texcoords   = mesh->texcoords();
        const auto colors      = mesh->colors();
        const bool has_uv      = texcoords.size() == positions.size();
        const bool has_color   = colors.size() == positions.size();
        const bool has_normals = mesh->normals().size() == positions.size();

        std::vector<std::uint32_t> of_vertex(positions.size(), detail::kNoIndex);
        std::vector<std::uint32_t> sources;
        sources.reserve(positions.size());
        const double tol2 = options.tolerance * options.tolerance;
        std::unordered_map<Cell, std::vector<std::uint32_t>, CellHash>       cells;
        std::unordered_map<ExactKey, std::vector<std::uint32_t>, ExactHash> exact;
        cells.reserve(positions.size());
        exact.reserve(positions.size());
        for (std::size_t vertex = 0; vertex < positions.size(); ++vertex) {
            if (!meter.tick()) {
                return detail::cancelledResult();
            }
            std::uint32_t matched = detail::kNoIndex;
            const auto consider = [&](const std::vector<std::uint32_t>& bucket, const bool exact_only) {
                for (const std::uint32_t candidate : bucket) {
                    if (candidate >= matched) {
                        break; // Buckets receive source ids in ascending order.
                    }
                    const auto& other = positions[sources[candidate]];
                    if (!exact_only) {
                        const double dx = static_cast<double>(positions[vertex].x) - static_cast<double>(other.x);
                        const double dy = static_cast<double>(positions[vertex].y) - static_cast<double>(other.y);
                        const double dz = static_cast<double>(positions[vertex].z) - static_cast<double>(other.z);
                        // Negated comparison: a NaN distance must fail the test rather than pass as "not greater".
                        if (!(dx * dx + dy * dy + dz * dz <= tol2)) {
                            continue;
                        }
                    }
                    if (sameAttributes(texcoords, has_uv && check_uv, colors, has_color && check_color,
                                       static_cast<std::uint32_t>(vertex), sources[candidate])) {
                        matched = candidate;
                        break; // The bucket is ascending, so this is its smallest matching candidate.
                    }
                }
            };
            if (options.tolerance == 0.0) {
                const ExactKey key{ detail::floatBits(positions[vertex].x), detail::floatBits(positions[vertex].y), detail::floatBits(positions[vertex].z) };
                if (const auto found = exact.find(key); found != exact.end()) {
                    consider(found->second, true);
                }
                if (matched == detail::kNoIndex) {
                    matched = static_cast<std::uint32_t>(sources.size());
                    sources.push_back(static_cast<std::uint32_t>(vertex));
                    exact[key].push_back(matched);
                }
            }
            else {
                const Cell cell = cellOf(positions[vertex], options.tolerance);
                for (std::int64_t dx = -1; dx <= 1; ++dx) {
                    for (std::int64_t dy = -1; dy <= 1; ++dy) {
                        for (std::int64_t dz = -1; dz <= 1; ++dz) {
                            if (const auto found = cells.find(Cell{ cell.x + dx, cell.y + dy, cell.z + dz }); found != cells.end()) {
                                consider(found->second, false);
                            }
                        }
                    }
                }
                if (matched == detail::kNoIndex) {
                    matched = static_cast<std::uint32_t>(sources.size());
                    sources.push_back(static_cast<std::uint32_t>(vertex));
                    cells[cell].push_back(matched);
                }
            }
            of_vertex[vertex] = matched;
        }
        if (sources.size() == positions.size()) {
            continue;
        }

        const auto              sizes = detail::faceSizes(*layout, topology);
        vn::models::UInt32Array kept_corners;
        vn::models::UInt32Array kept_offsets;
        kept_corners.reserve(topology.corners.size());
        kept_offsets.reserve(sizes.size() + 1u);
        if (*layout == detail::FaceLayout::Mixed) {
            kept_offsets.push_back(0u);
        }
        std::vector<std::uint32_t> mapped;
        std::size_t                cursor = 0u;
        for (const std::uint32_t size : sizes) {
            mapped.clear();
            if (mapped.capacity() < size) {
                mapped.reserve(size);
            }
            bool degenerate = false;
            for (std::uint32_t k = 0; k < size; ++k) {
                if (!meter.tick()) {
                    return detail::cancelledResult();
                }
                const std::uint32_t welded = of_vertex[topology.corners[cursor + k]];
                if (std::find(mapped.begin(), mapped.end(), welded) != mapped.end()) {
                    degenerate = true;
                }
                mapped.push_back(welded);
            }
            cursor += size;
            if (degenerate) {
                continue;
            }
            kept_corners.insert(kept_corners.end(), mapped.begin(), mapped.end());
            if (*layout == detail::FaceLayout::Mixed) {
                kept_offsets.push_back(static_cast<std::uint32_t>(kept_corners.size()));
            }
        }
        if (kept_corners.empty()) {
            result.ok      = false;
            result.changed = false;
            result.message = vn::String(u8"welding would remove every face of a mesh; use a smaller tolerance");
            return result;
        }

        std::vector<bool> used(sources.size(), false);
        for (const std::uint32_t corner : kept_corners) {
            used[corner] = true;
        }
        std::vector<std::uint32_t> remap(sources.size(), 0u);
        vn::models::Vec3fArray new_positions;
        vn::models::Vec2fArray new_texcoords;
        vn::models::Vec4fArray new_colors;
        std::uint32_t next = 0u;
        for (std::size_t id = 0; id < sources.size(); ++id) {
            if (!meter.tick()) {
                return detail::cancelledResult();
            }
            if (!used[id]) {
                continue;
            }
            remap[id] = next++;
            const std::uint32_t source = sources[id];
            new_positions.push_back(positions[source]);
            if (has_uv) {
                new_texcoords.push_back(texcoords[source]);
            }
            if (has_color) {
                new_colors.push_back(colors[source]);
            }
        }
        for (std::uint32_t& corner : kept_corners) {
            corner = remap[corner];
        }
        auto rebuilt = detail::buildIndexedMesh(*layout, std::move(new_positions), {}, std::move(new_texcoords),
                                                std::move(new_colors), std::move(kept_corners), std::move(kept_offsets),
                                                mesh->name());
        if (has_normals) {
            smoothNormals(*rebuilt);
        }
        entry.mesh = std::move(rebuilt);
        changed    = true;
    }
    if (!meter.finish()) {
        return detail::cancelledResult();
    }
    if (!changed) {
        result.ok      = true;
        result.changed = false;
        result.message = vn::String(u8"the model has no coincident vertices to weld");
        return result;
    }
    model.setMeshes(std::move(entries));
    result.ok      = true;
    result.changed = true;
    return result;
}

OperationResult weldVertices(vn::models::Model& model, const WeldOptions& options)
{
    return weldVertices(model, options, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
