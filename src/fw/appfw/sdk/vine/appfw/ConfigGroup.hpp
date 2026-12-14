#pragma once

#include "appfw_global.hpp"

#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

#include "ConfigItem.hpp"

VN_APPFW_NS_BEGIN

class ConfigRegistry;

/**
 * @brief Configuration group: a QGroupBox inside a tab of the configuration window.
 *
 * Created and owned by ConfigCategory::addGroup(); may carry label, description
 * and order metadata and host items (ConfigItem). Qt-free, non-copyable
 * (owned by the category).
 *
 * @note Lifetime: the returned pointers stay valid until their node is removed
 * (removeItem(), or removeGroup()/removeCategory()/clear() above it).
 * @note Threading: not synchronized; register before worker threads read the tree.
 */
class VN_APPFW_API ConfigGroup {
  public:
    ConfigGroup(const ConfigGroup&)            = delete;
    ConfigGroup& operator=(const ConfigGroup&) = delete;
    /**
     * @brief Destroys the group and every item it owns.
     */
    ~ConfigGroup();

    /**
     * @brief Adds an item.
     *
     * @param item Item descriptor.
     * @return true if added, false if the key already exists in the registry.
     */
    bool addItem(const ConfigItem& item);
    /**
     * @brief Removes the item with the given key.
     *
     * @param key Item key.
     * @return true if removed, false if not found.
     */
    bool removeItem(const String& key);
    /**
     * @brief All items (insertion order).
     *
     * @return Borrowed views of the items; the caller must not keep them past the node's removal.
     */
    std::vector<raw_ptr<const ConfigItem>> items() const;
    /**
     * @brief Looks up an item by key.
     *
     * @param key Item key.
     * @return The item (borrowed), or nullptr if not found.
     */
    raw_ptr<const ConfigItem> item(const String& key) const;

    /**
     * @brief Unique name (given at addGroup time).
     */
    const String& name() const;
    /**
     * @brief The configured group title; empty when the group has none.
     *
     * @note The fallback is the presenter's: `gui::ConfigWindow` shows name() when this is empty, so an empty answer
     *       here means "not configured", not "no title".
     */
    const String& label() const;
    /**
     * @brief Group tooltip.
     */
    const String& description() const;
    /**
     * @brief Sort weight (smaller comes first; default 0 = insertion order).
     */
    int order() const;

    /**
     * @brief Sets the group title.
     *
     * @param v Title to show; empty returns the node to the presenter's fallback.
     */
    ConfigGroup& label(const String& v);
    /**
     * @brief Sets the group tooltip.
     *
     * @param v Tooltip text.
     */
    ConfigGroup& description(const String& v);
    /**
     * @brief Sets the sort weight.
     *
     * @param v Sort weight; smaller comes first.
     */
    ConfigGroup& order(int v);

  private:
    ConfigGroup(String name, raw_ptr<ConfigRegistry> owner);
    friend class ConfigCategory;

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
