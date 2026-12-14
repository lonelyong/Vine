#pragma once

#include "appfw_global.hpp"

#include <memory>
#include <vector>

#include <vine/String.hpp>
#include <vine/raw_ptr.hpp>

#include "ConfigGroup.hpp"

VN_APPFW_NS_BEGIN

class ConfigRegistry;

/**
 * @brief Configuration category: corresponds to a tab in the configuration window.
 *
 * Created and owned by ConfigRegistry::addCategory(); may carry label, description
 * and order metadata and host groups (ConfigGroup). Qt-free, non-copyable
 * (owned by the registry).
 *
 * @note Lifetime: the returned pointers stay valid until their node is removed
 * (removeGroup(), or removeCategory()/clear() on the registry).
 * @note Threading: not synchronized; register before worker threads read the tree.
 */
class VN_APPFW_API ConfigCategory {
  public:
    ConfigCategory(const ConfigCategory&)            = delete;
    ConfigCategory& operator=(const ConfigCategory&) = delete;
    /**
     * @brief Destroys the category and every group it owns.
     */
    ~ConfigCategory();

    /**
     * @brief Adds a group.
     *
     * @param name Unique group name.
     * @return The new group (borrowed; owned by this category), or nullptr if a group with the same name exists.
     */
    raw_ptr<ConfigGroup> addGroup(String name);

    /**
     * @brief Returns the group with the given name, creating it if absent.
     *
     * Unlike addGroup() (which rejects duplicates), this never fails: repeated
     * calls with the same name share one group node.
     *
     * @param name Group name.
     * @return The existing or newly created group (borrowed; owned by this category).
     */
    raw_ptr<ConfigGroup> ensureGroup(String name);
    /**
     * @brief Removes the group with the given name.
     *
     * @param name Group name.
     * @return true if removed, false if not found.
     */
    bool removeGroup(const String& name);
    /**
     * @brief All groups (display order, stable-sorted by order).
     *
     * @return Borrowed views of the groups; the caller must not keep them past the node's removal.
     */
    std::vector<raw_ptr<ConfigGroup>> groups() const;
    /**
     * @brief Looks up a group by name.
     *
     * @param name Group name.
     * @return The group (borrowed), or nullptr if not found.
     */
    raw_ptr<ConfigGroup> group(const String& name) const;

    /**
     * @brief Unique name (given at addGroup time).
     */
    const String& name() const;
    /**
     * @brief The configured tab title; empty when the category has none.
     *
     * @note The fallback is the presenter's: `gui::ConfigWindow` shows name(), or "General" when that is empty too,
     *       so an empty answer here means "not configured", not "no title".
     */
    const String& label() const;
    /**
     * @brief Tab tooltip.
     */
    const String& description() const;
    /**
     * @brief Sort weight (smaller comes first; default 0 = insertion order).
     */
    int order() const;

    /**
     * @brief Sets the tab title.
     *
     * @param v Title to show; empty returns the node to the presenter's fallback.
     */
    ConfigCategory& label(const String& v);
    /**
     * @brief Sets the tab tooltip.
     *
     * @param v Tooltip text.
     */
    ConfigCategory& description(const String& v);
    /**
     * @brief Sets the sort weight.
     *
     * @param v Sort weight; smaller comes first.
     */
    ConfigCategory& order(int v);

  private:
    ConfigCategory(String name, raw_ptr<ConfigRegistry> owner);
    friend class ConfigRegistry;

    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
