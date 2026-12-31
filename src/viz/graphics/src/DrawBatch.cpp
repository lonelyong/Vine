#include <vine/graphics/DrawBatch.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

#include "DrawBatchHash.hpp"
#include "DrawBatchSelection.hpp"
#include "SceneContent.hpp"
#include "ViewMatch.hpp"

VN_GRAPHICS_NS_BEGIN

std::size_t DrawBatchRecipe::hash() const noexcept
{
    std::size_t hash = 0U;
    detail::mixBatchHash(hash, program_slot);
    detail::mixBatchHash(hash, material_slot);
    detail::mixBatchHash(hash, static_cast<std::uint64_t>(topology));
    detail::mixBatchHash(hash, transparent ? 1U : 0U);
    detail::mixBatchHash(hash, instanced ? 1U : 0U);
    detail::hashBatchRenderState(hash, authored_state);
    detail::mixBatchHash(hash, vertex_layout.attributes.size());
    for (const DrawBatchLayoutEntry& attribute : vertex_layout.attributes) {
        detail::mixBatchHash(hash, attribute.location);
        detail::mixBatchHash(hash, attribute.components);
    }
    return hash;
}

bool DrawBatch::operator==(const DrawBatch& other) const noexcept
{
    if (!(recipe == other.recipe) || records.size() != other.records.size()) {
        return false;
    }
    for (std::size_t index = 0U; index < records.size(); ++index) {
        if (!(records[index] == other.records[index])) {
            return false;
        }
    }
    return true;
}

/**
 * @brief The private owner of one list's content-table snapshot, selection payload and revisions.
 */
struct DrawBatchList::Storage {
    std::shared_ptr<const detail::SceneContent>      content{};
    std::shared_ptr<const detail::DrawBatchPayload> payload{};
    std::uint64_t                                   content_revision{ 0 };
};

DrawBatchList::DrawBatchList() = default;

DrawBatchList::~DrawBatchList() = default;

DrawBatchList::DrawBatchList(const DrawBatchList&) noexcept = default;

DrawBatchList& DrawBatchList::operator=(const DrawBatchList&) noexcept = default;

DrawBatchList::DrawBatchList(DrawBatchList&&) noexcept = default;

DrawBatchList& DrawBatchList::operator=(DrawBatchList&&) noexcept = default;

DrawBatchList::DrawBatchList(std::shared_ptr<const Storage> storage) noexcept
  : storage_(std::move(storage))
{}

bool DrawBatchList::empty() const noexcept
{
    return storage_ == nullptr || storage_->payload == nullptr || storage_->payload->records.empty();
}

std::span<const DrawBatchRecord> DrawBatchList::records() const noexcept
{
    if (storage_ == nullptr || storage_->payload == nullptr) {
        return {};
    }
    return std::span<const DrawBatchRecord>(storage_->payload->records.data(), storage_->payload->records.size());
}

std::span<const DrawBatch> DrawBatchList::batches() const noexcept
{
    if (storage_ == nullptr || storage_->payload == nullptr) {
        return {};
    }
    return std::span<const DrawBatch>(storage_->payload->batches.data(), storage_->payload->batches.size());
}

sptr<const GeometryDescription> DrawBatchList::geometryDescription(const std::uint32_t geometry_slot) const
{
    if (storage_ == nullptr || storage_->content == nullptr || geometry_slot >= storage_->content->geometries.size()) {
        return {};
    }
    return storage_->content->geometries.at(geometry_slot).description;
}

sptr<const MaterialDescription> DrawBatchList::materialDescription(const std::uint32_t material_slot) const
{
    if (storage_ == nullptr || storage_->content == nullptr || material_slot >= storage_->content->materials.size()) {
        return {};
    }
    return storage_->content->materials.at(material_slot).description;
}

MaterialBinding DrawBatchList::materialBinding(const std::uint32_t material_slot) const
{
    if (storage_ == nullptr || storage_->content == nullptr || material_slot >= storage_->content->materials.size()) {
        return MaterialBinding{};
    }
    return storage_->content->materials.at(material_slot).binding;
}

sptr<const ShaderProgramDescription> DrawBatchList::programDescription(const std::uint32_t program_slot) const
{
    if (storage_ == nullptr || storage_->content == nullptr || program_slot >= storage_->content->programs.size()) {
        return {};
    }
    return storage_->content->programs.at(program_slot).description;
}

std::uint64_t DrawBatchList::selectionRevision() const noexcept
{
    return storage_ != nullptr && storage_->payload != nullptr ? storage_->payload->selection_revision : 0U;
}

std::uint64_t DrawBatchList::contentRevision() const noexcept
{
    return storage_ != nullptr ? storage_->content_revision : 0U;
}

bool DrawBatchList::viewportUsed() const noexcept
{
    return storage_ != nullptr && storage_->payload != nullptr && storage_->payload->viewport_used;
}

bool DrawBatchList::requiresDepthTestAndWrite() const noexcept
{
    return storage_ != nullptr && storage_->payload != nullptr && storage_->payload->requires_depth_test_and_write;
}

namespace detail
{

std::shared_ptr<const DrawBatchList> DrawBatchBake::build(const SceneSnapshot& snapshot, const View& view)
{
    return bindPayload(buildDrawBatchPayload(snapshot, view), snapshot);
}

std::shared_ptr<const DrawBatchList> DrawBatchBake::bindPayload(const std::shared_ptr<const DrawBatchPayload>& payload,
                                                                const SceneSnapshot& snapshot)
{
    if (payload == nullptr) {
        return nullptr;
    }
    auto storage = std::make_shared<DrawBatchList::Storage>();
    storage->content = snapshot.content != nullptr ? snapshot.content : std::make_shared<const SceneContent>();
    storage->payload = payload;
    storage->content_revision = snapshot.content_revision;
    return std::shared_ptr<const DrawBatchList>(new DrawBatchList(std::move(storage)));
}

bool BatchSelectionCache::find(const vn::graphics::View& view, const std::uint64_t selection_revision, const std::uint64_t frame,
                               std::shared_ptr<const DrawBatchPayload>& payload) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.selection_revision == selection_revision &&
            matchesViewSelection(entry.camera, entry.viewport, entry.layer_mask, entry.viewport_sensitive, view))
        {
            entry.last_used_frame = frame;
            payload = entry.payload;
            return true;
        }
    }
    return false;
}

void BatchSelectionCache::touch(const vn::graphics::View& view, const std::uint64_t selection_revision, const std::uint64_t frame) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.selection_revision == selection_revision &&
            matchesViewSelection(entry.camera, entry.viewport, entry.layer_mask, entry.viewport_sensitive, view))
        {
            entry.last_used_frame = frame;
            return;
        }
    }
}

void BatchSelectionCache::store(const vn::graphics::View& view, const std::uint64_t selection_revision,
                                std::shared_ptr<const DrawBatchPayload> payload, const std::uint64_t frame)
{
    Entry entry;
    entry.camera             = view.camera;
    entry.viewport           = view.viewport;
    entry.layer_mask         = view.layer_mask;
    entry.selection_revision = selection_revision;
    entry.viewport_sensitive = payload != nullptr && payload->viewport_used;
    entry.payload            = std::move(payload);
    entry.last_used_frame    = frame;
    entries_.push_back(std::move(entry));
}

void BatchSelectionCache::beginFrame(const std::uint64_t frame)
{
    if (frame == 0U) {
        return;
    }
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [frame](const Entry& entry) { return entry.last_used_frame + 1U < frame; }),
                   entries_.end());
}

} // namespace detail

VN_GRAPHICS_NS_END
