#pragma once
#include "graphics_global.hpp"

#include <cstdint>
#include <memory>
#include <vector>

#include "View.hpp"
#include "DrawItem.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief The ONE question a frame asks about a drawable set: "what would this view draw, from you".
 *
 * @details
 * - WHY AN INTERFACE. A frame's shape is a set of VIEWS (see DrawPacket), and the commands behind a view come
 *   from something that owns the content. The frame machinery reaches that content through the immutable
 *   publication (`detail::SnapshotSource`, which reads a `SceneSnapshot` on the engine thread), and a host building a
 *   frame by hand may supply its own implementation. `Scene::collectDrawItems` is the content-side query that
 *   produces the publication's rows, not a second frame source.
 * - IT IS A VIEW QUERY, NOT A SCENE QUERY. The answer is a pure function of the source's state and the view: one
 *   implementation may memoise it per epoch and per view (the snapshot source does), another may hold no graph at all
 *   (a publication selects from its own rows). Neither is part of this contract.
 * - THE ANSWER IS SHARED AND IMMUTABLE. Every pass of a frame that draws the same view hands the same list to the
 *   backend, and a command is never rewritten per pass (a pass' overrides are resolved by the backend, see
 *   `PassDraw`). The returned value is what keeps that list alive for the frame.
 *
 * @warning
 * - Called from the thread that owns the frame's collection. The snapshot source answers from an immutable value (so
 *   it answers on the engine thread); a host-provided source must follow the rule its own state requires.
 */
class VN_GRAPHICS_API DrawListSource {
  public:
    DrawListSource()          = default;
    virtual ~DrawListSource();

    DrawListSource(const DrawListSource&)            = delete;
    DrawListSource& operator=(const DrawListSource&) = delete;

    /**
     * @brief Collects the commands @p view draws from this source.
     *
     * @param view The view to collect for: its camera value, its device-pixel area and the layers it draws.
     * @return The commands, in draw order; empty when nothing is drawn. Shared because every pass of a frame that
     *         draws this view names the same list.
     */
    [[nodiscard]] virtual std::shared_ptr<const std::vector<DrawItem>> collectDrawItems(const View& view) const = 0;
};

VN_GRAPHICS_NS_END
