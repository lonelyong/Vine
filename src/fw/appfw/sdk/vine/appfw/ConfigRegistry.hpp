#pragma once

#include "appfw_global.hpp"

#include <cstddef>
#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

#include "ConfigCategory.hpp"
#include "ConfigStandard.hpp"

VN_APPFW_NS_BEGIN

/**
 * @brief Configuration registry: plugins build a "category -> group -> item"
 * display tree here.
 *
 * Stores metadata only, not values (values live in ConfigManager); the tree
 * structure is the display order and it also provides whole-tree queries.
 * Qt-free.
 *
 * @note Lifetime: the query functions return borrowed pointers into the tree, which stay valid until their node is
 * removed (removeCategory/removeGroup/removeItem/clear).
 * @note Threading: the registry is not synchronized. Register during startup and
 * plugin loading, before worker threads read the tree.
 */
class VN_APPFW_API ConfigRegistry {
  public:
    /**
     * @brief Creates an empty registry.
     */
    ConfigRegistry();
    /**
     * @brief Destroys the registry and every node it owns.
     */
    ~ConfigRegistry();

    ConfigRegistry(const ConfigRegistry&)            = delete;
    ConfigRegistry& operator=(const ConfigRegistry&) = delete;

    /**
     * @brief Adds a category.
     *
     * @param name Unique category name.
     * @return The new category (borrowed; owned by the registry), or nullptr if a category with the same name exists.
     */
    raw_ptr<ConfigCategory> addCategory(String name);

    /**
     * @brief Returns the category with the given name, creating it if absent.
     *
     * Unlike addCategory() (which rejects duplicates), this never fails:
     * repeated calls with the same name share one category node.
     *
     * @param name Category name.
     * @return The existing or newly created category (borrowed; owned by the registry).
     */
    raw_ptr<ConfigCategory> ensureCategory(String name);

    /**
     * @brief Returns the standard category, creating it with its canonical name, label and order when absent.
     *
     * @details
     * - The canonical values are the node's DEFAULT, written when this call creates the node: an existing category is
     *   returned unchanged, so a product that renamed or reordered a standard category keeps that choice when another
     *   item is registered anywhere in the tree (`G1`: the creator states the node's facts once).
     *
     * @param id Standard category.
     * @return The standard category (borrowed; owned by the registry); never null.
     */
    raw_ptr<ConfigCategory> standardCategory(StandardCategory id);

    /**
     * @brief Returns the standard group inside a standard category, creating it with its canonical name and label
     * when absent.
     *
     * @details
     * - Same rule as standardCategory(): the canonical label is written only when this call creates the group, so an
     *   existing group keeps a product's own title.
     *
     * @param cat Standard category.
     * @param grp Standard group.
     * @return The standard group (borrowed; owned by the registry); never null.
     */
    raw_ptr<ConfigGroup> standardGroup(StandardCategory cat, StandardGroup grp);

    /**
     * @brief Adds an item under a standard category/group and records its owner.
     *
     * @param cat Standard category.
     * @param grp Standard group.
     * @param item Item descriptor; its key must already be namespaced.
     * @param owner Plugin name owning the item; empty records no owner and
     * drops an owner recorded for the same key earlier.
     * @return true if added, false if the key already exists.
     */
    bool addItem(StandardCategory cat, StandardGroup grp, const ConfigItem& item, String owner = {});

    /**
     * @brief Returns all items owned by the given plugin.
     *
     * @param plugin_name Plugin name.
     * @return Borrowed views of the plugin's registered items, ordered by key.
     */
    std::vector<raw_ptr<const ConfigItem>> itemsForPlugin(const String& plugin_name) const;

    /**
     * @brief Returns the keys of the items whose value is read once at startup (ConfigItem::isRestartRequired()).
     *
     * @details
     * - Registry-only: it answers which keys carry the policy, not whether any of them actually needs a restart -
     *   that comparison needs the values (`Application::pendingRestartKeys()`).
     *
     * @return Keys ordered by name.
     */
    std::vector<String> restartRequiredKeys() const;

    /**
     * @brief Removes all items owned by the given plugin.
     *
     * @param plugin_name Plugin name.
     * @return true if at least one item was removed.
     */
    bool removeItemsForPlugin(const String& plugin_name);

    /**
     * @brief Removes the category with the given name.
     *
     * @param name Category name.
     * @return true if removed, false if not found.
     */
    bool removeCategory(const String& name);
    /**
     * @brief Clears the whole tree.
     */
    void clear();

    /**
     * @brief All categories (display order, stable-sorted by order).
     *
     * @return Borrowed views of the categories; the caller must not keep them past the node's removal.
     */
    std::vector<raw_ptr<ConfigCategory>> categories() const;
    /**
     * @brief Looks up a category by name.
     *
     * @param name Category name.
     * @return The category (borrowed), or nullptr if not found.
     */
    raw_ptr<ConfigCategory> category(const String& name) const;

    /**
     * @brief Total number of items (sum over all groups in the tree).
     *
     * @return The item count across every category and group.
     */
    std::size_t itemCount() const;
    /**
     * @brief Looks up an item by key across the whole tree.
     *
     * @param key Item key.
     * @return The item (borrowed), or nullptr if not found.
     */
    raw_ptr<const ConfigItem> item(const String& key) const;
    /**
     * @brief Removes the item with the given key across the whole tree.
     *
     * @param key Item key.
     * @return true if removed, false if not found.
     */
    bool removeItem(const String& key);

  private:
    /**
     * @brief Drops owner records whose item is no longer in the tree.
     *
     * The tree can be edited through any of its nodes (ConfigCategory::removeGroup,
     * ConfigGroup::removeItem, ...), so the owner map is treated as a cache that is
     * also validated whenever it is read.
     */
    void pruneOwners();

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
