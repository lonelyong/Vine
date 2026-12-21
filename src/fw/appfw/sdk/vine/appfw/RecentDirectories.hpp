#pragma once

#include "appfw_global.hpp"

#include <filesystem>
#include <memory>

#include <vine/Ptr.hpp>
#include <vine/String.hpp>

VN_APPFW_NS_BEGIN

class ConfigManager;

/**
 * @brief Where the user was last: the directory the product's file pickers open at, and what a pick records.
 *
 * @details
 * - ONE PRODUCT'S DIRECTORY, PERSISTED IN THE SHARED CONFIGURATION: every product of this tree shares `Vine.json`
 *   (AppConfig::name), so the directory is stored under the product-scoped key of configKey() - one product's file
 *   dialog does not start where another product's user was last.
 * - THE PICKERS USE IT, NOT THE COMMANDS: every dialog in the application resolves where it opens through
 *   startPath() and states what the user picked through remember(), so Open, Save-as, Export and the command forms
 *   share one place the user was last without any command carrying a directory of its own.
 * - IT HOLDS ONE DIRECTORY (the most recent one). A list of recent directories has no consumer yet; adding one is a
 *   new need, not a field to reserve today (G8).
 * - The service lives with the Application and is reached through Application::recentDirectories().
 *
 * THREAD AFFINITY: application thread only (the pickers and the configuration file's writers).
 */
class VN_APPFW_API RecentDirectories {
  public:
    /**
     * @brief Builds the product's directory memory over the configuration.
     *
     * @param config     Configuration the directory is stored in, borrowed; nullptr means nothing is remembered.
     * @param product_id Product whose directory this is (AppConfig::product_id); empty for a host with no product id.
     */
    RecentDirectories(rptr<ConfigManager> config, String product_id);
    ~RecentDirectories();

  public:
    /**
     * @brief Returns the directory the user last picked a file or directory in.
     *
     * @details
     * - The stored directory is checked once here: one the user has since deleted or moved answers empty, so a
     *   picker falls back to the platform's default instead of opening at a place that is gone.
     *
     * @return The last directory; empty when none was recorded, or when the recorded one no longer exists.
     */
    std::filesystem::path lastDirectory() const;

    /**
     * @brief Returns the path a file dialog opens at, given what its caller suggests.
     *
     * @details
     * - A SUGGESTION THAT NAMES A DIRECTORY WINS: an absolute path, or any path with a parent, is used as it stands
     *   (a file path in it makes the dialog select that file - the save-as suggestion's shape).
     * - A BARE NAME LANDS IN THE LAST DIRECTORY: a suggestion with no parent (a file name a save-as offers) is joined
     *   to the last directory when one is recorded, so the dialog opens where the user last picked with the name
     *   filled in.
     * - NO SUGGESTION FALLS BACK to the last directory; with none recorded the answer is empty, which is the
     *   platform's own default.
     *
     * @param suggested Caller's suggestion (the field's text, a suggested name); may be empty.
     * @return The path to start the dialog at; empty for "the platform decides".
     */
    std::filesystem::path startPath(const std::filesystem::path& suggested = {}) const;

    /**
     * @brief Records what the user picked: a file contributes its directory, a directory itself.
     *
     * @details
     * - A picked path that names an existing directory is the directory; anything else (a file, a file name a save-as
     *   typed) contributes its parent directory.
     * - A path with no parent (a bare file name) and an empty path record nothing, and recording the directory that is
     *   already stored writes nothing.
     *
     * @param picked The path a dialog returned; may be empty (the dialog was cancelled).
     */
    void remember(const std::filesystem::path& picked);

  public:
    /**
     * @brief Returns the configuration key a product's last directory is stored under.
     *
     * @param product_id Product whose directory it is; empty answers the unscoped key.
     * @return `files.last_directory.<product_id>`, or `files.last_directory` for an empty id.
     */
    static String configKey(const String& product_id);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
