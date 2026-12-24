#pragma once

#include <memory>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/appfw/AppConfig.hpp>

namespace vn::appfw::gui
{
class BackstagePage;
class MainWindow;
class RibbonAction;
}

namespace vn::app_shell
{

/**
 * @brief Owns the Backstage "Recent" page: one command item per recent document, rebuilt whenever the list changes.
 *
 * @details
 * - THE PAGE BINDS THE FRAMEWORK OPEN FLOW: an entry's type, source and recorded format come from
 *   `RecentDocuments::reopenFor()`; the flow (`DocumentFileFlow::readerForOpen()`) resolves the request to a readable
 *   format, and the item binds `open_document` with `{type, format (when recorded), input: sourceText(source)}`. The
 *   recent service names no command.
 * - ONE PAGE, REBUILT FROM THE LIST: the entries change while the application runs (an opened document, a save-as, a
 *   format registered at load), so the page is withdrawn and built again from the list whenever
 *   `RecentDocuments::changed` fires. An entry whose source the file flow cannot resolve, or whose command the
 *   product's policy does not show, is not offered - a row that reopens nothing is not an entry.
 * - AN EMPTY LIST IS NO PAGE: a navigation page left with nothing is not added; the page appears when the first
 *   reopenable entry exists and leaves when there is none.
 * - THE PAGE SITS AFTER THE PRODUCT'S OPEN PAGE (role `Open`): the file surface reads New -> Open -> Recent -> Save.
 * - The page carries its own provider id (`app_shell.recent`), so a rebuild withdraws only this page; destroying the
 *   owner withdraws what it last added (the plugin does that on unload).
 */
class RecentPage
{
  public:
    RecentPage();
    ~RecentPage();

    RecentPage(const RecentPage&)            = delete;
    RecentPage& operator=(const RecentPage&) = delete;

  public:
    /**
     * @brief Installs the page into the window's Backstage and follows the recent-documents list.
     *
     * @details
     * - Nothing is installed when the application has no recent-documents service or the window has no Backstage: a
     *   host without those has nothing to show the list in.
     * - A page installed before is withdrawn first, so calling this twice leaves one page.
     *
     * @param window Window whose Backstage receives the page.
     * @param policy Product command policy (an entry's command the product hides gets no row).
     */
    void install(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy);

    /**
     * @brief Stops following the list and withdraws the page this object last added.
     */
    void uninstall();

  private:
    /// Withdraws the page as it was built and adds it again from the list as it is now.
    void rebuild();

    /// Withdraws the page this object built (if any) and releases its items.
    void withdraw();

    // The window is resolved again on every rebuild (MainWindow::current()), never kept: the window may be destroyed
    // before its owner unloads the plugin, and a kept pointer would dangle.
    vn::appfw::CommandPolicy                                 policy_;
    std::unique_ptr<vn::appfw::gui::BackstagePage>           page_;
    std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>> items_;
    vn::Connection                                           changed_;
};

} // namespace vn::app_shell
