#pragma once

#if defined(VN_BREPIO_HAS_OCCT)

#include <mutex>

#include <TDocStd_Document.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ShapeTool.hxx>

VN_BREPIO_NS_BEGIN

namespace detail
{

/**
 * @brief Serializes XCAF document work inside this module.
 *
 * @details
 * - `XCAFApp_Application::GetApplication()` is a process singleton and `XCAFDoc_ShapeTool::AutoNaming()` is a
 *   process-wide switch, so independent documents cannot be created, transferred and closed concurrently without
 *   racing on OCCT's global XCAF state. One process-local mutex owns that boundary for reads and assembly writes.
 *
 * @return The module's XCAF mutex.
 */
inline std::mutex& xcafMutex()
{
    static std::mutex mutex;
    return mutex;
}

/**
 * @brief One XCAF document under the module's XCAF lock with auto-naming disabled for its lifetime.
 *
 * @details
 * - The lock is held from document creation through close, so no second XCAF read/write changes the shared
 *   auto-naming switch or the XCAF application while this document is live.
 * - Destruction closes the document before releasing the lock and restores the previous auto-naming setting; an
 *   exception during construction restores the setting before propagating.
 */
class XcafDocumentScope final {
  public:
    /**
     * @brief Acquires the XCAF lock, disables auto-naming and creates an empty XCAF document.
     */
    XcafDocumentScope()
      : lock_(xcafMutex())
      , previous_auto_naming_(XCAFDoc_ShapeTool::AutoNaming())
    {
        XCAFDoc_ShapeTool::SetAutoNaming(false);
        try {
            const auto application = XCAFApp_Application::GetApplication();
            if (!application.IsNull()) {
                application->NewDocument("MDTV-XCAF", document_);
            }
        }
        catch (...) {
            XCAFDoc_ShapeTool::SetAutoNaming(previous_auto_naming_);
            throw;
        }
    }

    /**
     * @brief Closes the document, restores auto-naming and releases the XCAF lock.
     */
    ~XcafDocumentScope()
    {
        try {
            if (!document_.IsNull()) {
                const auto application = XCAFApp_Application::GetApplication();
                if (!application.IsNull()) {
                    application->Close(document_);
                }
            }
        }
        catch (...) {
            // A destructor cannot report a close failure; the lock still releases and auto-naming is restored.
        }
        XCAFDoc_ShapeTool::SetAutoNaming(previous_auto_naming_);
    }

    XcafDocumentScope(const XcafDocumentScope&)            = delete;
    XcafDocumentScope& operator=(const XcafDocumentScope&) = delete;

    /**
     * @brief Reports whether document creation succeeded.
     *
     * @return true when the scope holds a live XCAF document.
     */
    bool isValid() const noexcept
    {
        return !document_.IsNull();
    }

    /**
     * @brief Returns the document created by this scope.
     *
     * @return Borrowed document handle; null when `!isValid()`.
     */
    const occ::handle<TDocStd_Document>& document() const noexcept
    {
        return document_;
    }

  private:
    std::unique_lock<std::mutex>  lock_;                 ///< Serializes XCAF global state; released last.
    bool                          previous_auto_naming_; ///< Auto-naming value restored on destruction.
    occ::handle<TDocStd_Document> document_;             ///< Document owned by this scope; may be null.
};

} // namespace detail

VN_BREPIO_NS_END

#endif // defined(VN_BREPIO_HAS_OCCT)
