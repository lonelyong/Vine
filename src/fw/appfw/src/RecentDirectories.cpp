#include <vine/appfw/RecentDirectories.hpp>

#include <system_error>

#include <vine/appfw/ConfigManager.hpp>

VN_APPFW_NS_BEGIN

struct RecentDirectories::Impl {
    /// Configuration the directory is stored in; nullptr for a service that remembers nothing.
    ConfigManager* config{ nullptr };
    /// Key this product's directory lives under (configKey()).
    String key;
};

RecentDirectories::RecentDirectories(rptr<ConfigManager> config, String product_id)
  : d(std::make_unique<Impl>())
{
    d->config = config;
    d->key    = configKey(product_id);
}

RecentDirectories::~RecentDirectories() = default;

std::filesystem::path RecentDirectories::lastDirectory() const
{
    if (d->config == nullptr) {
        return {};
    }
    const String text = d->config->getString(d->key, String{});
    if (text.empty()) {
        return {};
    }

    const std::filesystem::path directory(text.as_std_u8str());
    std::error_code             error;
    if (!std::filesystem::is_directory(directory, error)) {
        return {}; // the stored directory is gone: a picker falls back to the platform's default
    }
    return directory;
}

std::filesystem::path RecentDirectories::startPath(const std::filesystem::path& suggested) const
{
    const std::filesystem::path last = lastDirectory();

    if (suggested.empty()) {
        return last;
    }
    if (suggested.has_parent_path()) {
        return suggested; // the caller named a place: it wins as it stands (a file path selects that file)
    }
    if (!last.empty()) {
        return last / suggested; // a bare name (a save-as suggestion) lands where the user last picked
    }
    return suggested;
}

void RecentDirectories::remember(const std::filesystem::path& picked)
{
    if (picked.empty() || d->config == nullptr) {
        return;
    }

    std::error_code error;
    const std::filesystem::path directory =
      std::filesystem::is_directory(picked, error) ? picked : picked.parent_path();
    if (directory.empty()) {
        return;
    }

    const String text(directory.u8string());
    if (d->config->getString(d->key, String{}) == text) {
        return; // the directory the user was last in is unchanged
    }
    d->config->setString(d->key, text);
}

String RecentDirectories::configKey(const String& product_id)
{
    if (product_id.empty()) {
        return String(u8"files.last_directory");
    }
    return String(u8"files.last_directory.") + product_id;
}

VN_APPFW_NS_END
