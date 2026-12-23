#pragma once

#include <memory>
#include <vector>

#include <vine/Signal.hpp>
#include <vine/appfw/AppConfig.hpp>

namespace vn::appfw
{
class DocumentManager;
}

namespace vn::appfw::gui
{
class BackstagePage;
class MainWindow;
class RibbonAction;
}

namespace vn::app_shell
{

/**
 * @brief Owns the shell's standard Backstage file pages: "Open" (one file-first entry whenever some registered type
 *        has a readable format with a file suffix) and "Save" (the shell's save commands when a registered type has a
 *        writable format).
 *
 * @details
 * - THE PAGES ARE BUILT FROM THE FORMAT REGISTRY, NOT PRODUCT CODE: the Open page offers ONE entry, bound to the
 *   framework's open flow `open_document` with no fixed values, because the picked file's suffix selects the format
 *   and its type (`DocumentFileFlow::openFilters()` over the app-wide registry); the Save page exists when at least
 *   one registered type derives `can_save` from a writable format. The shell never names a product command.
 * - REBUILT WHEN THE TYPE REGISTRY CHANGES: a type or a format is registered while the application runs (after the
 *   shell loaded), so the pages follow `DocumentManager::types_changed` and are withdrawn and rebuilt from the
 *   registry as it is now.
 * - THE SAVE PAGE IS THE WRITE HALF OF THE FILE SURFACE: its entries are the shell's `save_document` /
 *   `save_document_as` (`appfw-backstage.md` 2.9), and the page exists only when a registered type can be written
 *   (`DocumentTypeInfo::can_save`).
 * - AN EMPTY PAGE IS NO PAGE: no type with a file open flow leaves no Open page, no saveable type leaves no Save
 *   page, and the command policy (`CommandPolicy`) hides an entry (a hidden command produces no row and a page left
 *   with no row is not added).
 * - The pages carry their own provider id (`app_shell.files`), so a rebuild withdraws only these pages; destroying
 *   the owner withdraws what it last added (the plugin does that on unload).
 */
class FilePages
{
  public:
    FilePages();
    ~FilePages();

    FilePages(const FilePages&)            = delete;
    FilePages& operator=(const FilePages&) = delete;

  public:
    /**
     * @brief Installs the shell's Open and Save pages into the window's Backstage and follows the type registry.
     *
     * @details
     * - Nothing is installed when the window has no Backstage: a host without one has nothing to show the pages in.
     * - Pages installed before are withdrawn first, so calling this twice leaves one pair.
     *
     * @param window    Window whose Backstage receives the pages.
     * @param policy    Product command policy (an entry whose command the product hides gets no row).
     * @param documents Document type registry the pages are built from (borrowed; outlives the application).
     */
    void install(vn::appfw::gui::MainWindow& window, const vn::appfw::CommandPolicy& policy,
                 vn::appfw::DocumentManager& documents);

    /**
     * @brief Stops following the registry and withdraws the pages this object last added.
     */
    void uninstall();

  private:
    /// Withdraws the pages as they were built and adds them again from the registry as it is now.
    void rebuild();

    /// Withdraws the pages this object built (if any) and releases their items.
    void withdraw();

    // The window is resolved again on every rebuild (MainWindow::current()), never kept: the window may be destroyed
    // before its owner unloads the plugin, and a kept pointer would dangle.
    vn::appfw::CommandPolicy                                   policy_;
    vn::appfw::DocumentManager*                                documents_{ nullptr };
    std::unique_ptr<vn::appfw::gui::BackstagePage>             open_page_;
    std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>> open_items_;
    std::unique_ptr<vn::appfw::gui::BackstagePage>             save_page_;
    std::vector<std::unique_ptr<vn::appfw::gui::RibbonAction>> save_items_;
    vn::Connection                                             types_changed_;
};

} // namespace vn::app_shell
