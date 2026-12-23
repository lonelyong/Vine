#pragma once

#include <vector>

#include <vine/String.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace robotstudio
{

/**
 * @brief Creates a new device document of one kind and makes it current.
 *
 * @details
 * - `kind` is a choice from the kit's catalogue (`kit::deviceKinds()`), the SAME declaration the `device` type
 *   registers, so a New entry, a script and the generic `create_document type=device` state one request and are
 *   checked by one rule (`G1`, `G4`).
 * - The kind is part of what the definition IS (`<device kind>`, round-tripped by `DeviceIO`), not a later edit: a
 *   positioner exists as one from the moment it is created, exactly as the reference builder offers it.
 * - Creating is not opening: the new document has NO source, so a save has to choose one first.
 */
class CreateDeviceCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(CreateDeviceCommand, u8"create_device")

  public:
    vn::String group() const override;

    vn::String description() const override;

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    /**
     * @brief Creating needs neither a document nor a view: it makes one.
     *
     * @return No prerequisite.
     */
    vn::appfw::CommandRequirements requirements() const override
    {
        return {};
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace robotstudio
