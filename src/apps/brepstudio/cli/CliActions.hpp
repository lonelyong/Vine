#pragma once

#include <vector>

#include <vine/appfw/cli/CliOptions.hpp>

namespace brepstudio::cli
{

/**
 * @brief Returns the standalone product actions BrepStudio's console front end exposes.
 *
 * @details
 * - These are the CLI's top-level product actions, not session commands: `convert` takes explicit input, output and
 *   configuration and orchestrates the product kit's read-and-export behavior without a document or GUI host.
 * - Each entry is declared explicitly here so the front end's action surface is visible in one place and cannot grow
 *   implicitly from the plugin command registry (commands act on an open document and run through `exec`).
 *
 * @return One descriptor per exposed product action.
 */
std::vector<vn::appfw::CliProductAction> cliActions();

} // namespace brepstudio::cli
