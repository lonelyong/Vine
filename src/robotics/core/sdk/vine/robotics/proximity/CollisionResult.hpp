#pragma once

#include <vine/robotics/robot_core_global.hpp>

#include <algorithm>
#include <chrono>
#include <ostream>
#include <unordered_map>
#include <vector>

#include "CollisionContact.hpp"
#include "CollisionPair.hpp"

VN_ROBOTICS_PROXIMITY_NS_BEGIN

/**
 * @brief Snapshot of one collision query.
 *
 * Contacts are grouped by the unordered owner pair that collided, so the
 * result maps each owner pair to the contacts between their collision bodies.
 */
struct CollisionResult {
    /// Whether the query completed.
    bool is_done{};
    /// Contacts grouped by owner pair; an empty vector means "this pair was
    /// checked and did not collide" and is not a collision anywhere below.
    std::unordered_map<CollisionPair, std::vector<CollisionContact>, CollisionPairHasher> pairs;
    /// Time spent by the query.
    std::chrono::steady_clock::duration time_cost{};

    /**
     * @brief Checks whether the contacts recorded for one owner pair collide.
     *
     * The single definition of "this pair collides": at least one contact was
     * recorded. Backends may keep a pair with an empty contact vector (it
     * records that the pair was checked), and no query counts it.
     *
     * @param contacts The contacts recorded for one owner pair.
     * @return true when contacts is not empty.
     */
    static bool pairCollides(const std::vector<CollisionContact>& contacts) noexcept
    {
        return !contacts.empty();
    }

    /**
     * @brief Returns whether any collision was detected.
     *
     * @return true when at least one pair has contacts.
     */
    bool hasCollision() const
    {
        return std::any_of(pairs.begin(), pairs.end(), [](const auto& entry) { return pairCollides(entry.second); });
    }

    /**
     * @brief Checks whether both results collide the same owner pairs.
     *
     * Only pairs with contacts are compared; an empty contact list records a
     * checked pair without a collision and does not take part in the
     * comparison. Contact counts and positions are ignored.
     *
     * @param other The other result.
     * @return true when the colliding pairs match.
     */
    bool hasSameCollisionPairsAs(const CollisionResult& other) const
    {
        const auto colliding_count = [](const auto& entries) {
            return std::count_if(entries.begin(), entries.end(), [](const auto& entry) { return pairCollides(entry.second); });
        };
        if (colliding_count(pairs) != colliding_count(other.pairs)) {
            return false;
        }
        for (const auto& [pair, contacts] : pairs) {
            if (!pairCollides(contacts)) {
                continue;
            }
            const auto it = other.pairs.find(pair);
            if (it == other.pairs.end() || !pairCollides(it->second)) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Prints the result to a stream.
     *
     * @param os The output stream.
     */
    void print(std::ostream& os) const
    {
        os << "CollisionResult{ done=" << is_done << " pairs=" << pairs.size() << " }\n";
        for (const auto& [pair, contacts] : pairs) {
            os << "  pair: " << (pair.object1 ? pair.object1->name().as_std_str() : "null") << " <-> "
               << (pair.object2 ? pair.object2->name().as_std_str() : "null") << " contacts=" << contacts.size() << "\n";
        }
    }
};

VN_ROBOTICS_PROXIMITY_NS_END
