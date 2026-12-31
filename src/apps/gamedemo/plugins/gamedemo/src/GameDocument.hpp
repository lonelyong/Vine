#pragma once

#include <vine/String.hpp>
#include <vine/appfw/Document.hpp>

namespace gamedemo
{

/**
 * @brief The demo's document: one generated walking level, with no editable data or file source.
 */
class GameDocument final : public vn::appfw::Document
{
  public:
    /// Document type id registered by the product plugin and used by `--open`.
    static constexpr const char8_t* kTypeId = u8"gamedemo.world";

  public:
    /**
     * @brief Returns the registered document type id.
     *
     * @return The type id (`gamedemo.world`).
     */
    vn::String typeId() const override
    {
        return kTypeId;
    }

    /**
     * @brief Returns the title shown in the window and tab.
     *
     * @return The document title.
     */
    vn::String title() const override
    {
        return u8"Walking Demo";
    }

    /**
     * @brief Reports whether the generated demo level has unsaved changes.
     *
     * @return Always false; the demo document has no editable content.
     */
    bool isDirty() const override
    {
        return false;
    }
};

} // namespace gamedemo
