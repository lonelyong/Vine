#pragma once

#include <vine/appfw/Plugin.hpp>

namespace gamedemo
{

/**
 * @brief GameDemo content plugin: registers the demo document type and its 3D view, and opens the default scene.
 */
class GameDemoPlugin final : public vn::appfw::Plugin
{
  public:
    GameDemoPlugin();
    ~GameDemoPlugin() override;

  public:
    /**
     * @brief Registers the document type and, on a rendering GUI host, its view.
     *
     * @param context Plugin load context; borrowed for the call.
     * @return Task completing when registration is done.
     */
    vn::async::Task<void> load(vn::appfw::PluginLoadContext* context) override;

    /**
     * @brief Opens the demo scene when the host has no document and no `--open` type was requested.
     *
     * @param context Plugin load context; borrowed for the call.
     * @return Task completing when the default document is selected.
     */
    vn::async::Task<void> postLoad(vn::appfw::PluginLoadContext* context) override;
};

} // namespace gamedemo
