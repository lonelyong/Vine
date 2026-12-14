#include <vine/appfw/PluginInstallResult.hpp>

#include <utility>

VN_APPFW_NS_BEGIN

PluginInstallResult::PluginInstallResult(PluginInstallRefusal refusal, String id, String reason)
  : id_(std::move(id))
  , refusal_(refusal)
  , reason_(std::move(reason))
{}

PluginInstallResult PluginInstallResult::installed(String id)
{
    return PluginInstallResult(PluginInstallRefusal::None, std::move(id), String{});
}

PluginInstallResult PluginInstallResult::refused(PluginInstallRefusal refusal, String reason)
{
    return PluginInstallResult(refusal, String{}, std::move(reason));
}

bool PluginInstallResult::isInstalled() const noexcept
{
    return refusal_ == PluginInstallRefusal::None;
}

const String& PluginInstallResult::id() const noexcept
{
    return id_;
}

PluginInstallRefusal PluginInstallResult::refusal() const noexcept
{
    return refusal_;
}

const String& PluginInstallResult::reason() const noexcept
{
    return reason_;
}

PluginUninstallResult::PluginUninstallResult(PluginUninstallRefusal refusal, String reason)
  : refusal_(refusal)
  , reason_(std::move(reason))
{}

PluginUninstallResult PluginUninstallResult::removed()
{
    return PluginUninstallResult(PluginUninstallRefusal::None, String{});
}

PluginUninstallResult PluginUninstallResult::refused(PluginUninstallRefusal refusal, String reason)
{
    return PluginUninstallResult(refusal, std::move(reason));
}

bool PluginUninstallResult::isRemoved() const noexcept
{
    return refusal_ == PluginUninstallRefusal::None;
}

PluginUninstallRefusal PluginUninstallResult::refusal() const noexcept
{
    return refusal_;
}

const String& PluginUninstallResult::reason() const noexcept
{
    return reason_;
}

VN_APPFW_NS_END
