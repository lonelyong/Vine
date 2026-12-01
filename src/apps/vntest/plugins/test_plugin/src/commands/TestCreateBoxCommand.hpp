#pragma once

#include <vine/appfw/Command.hpp>
#include <vine/appfw/command_export.hpp>

namespace vn::test_plugin
{

/**
 * @brief Coroutine test command with two parameter sets: a box by dimensions, or a box by two opposite corners.
 *
 * @details
 * - The spellings are DECLARED, not parsed by hand: `test_createbox size <l> <w> <h>` (the default set, so the bare
 *   `test_createbox <l> <w> <h>` works too) and `test_createbox corners <x,y,z> <x,y,z>`. The framework validates
 *   the invocation, converts the values and asks for the missing ones in an interactive text entry; the body
 *   reads typed values and never re-parses a token.
 * - A token that does not fit the chosen set is a caller error (`InvalidArguments` plus the usage); it is never
 *   replaced by a prompt, because asking again would hide the mistake.
 * - Both spellings converge on the same box: nothing downstream can tell which one was used. The semantic checks
 *   (positive dimensions, two corners that do not share an axis) stay here - they are facts the declaration cannot
 *   state.
 */
class TestCreateBoxCommand : public vn::appfw::Command {
    VN_OBJECT_META_DECL;
    VN_DECLARE_COMMAND(TestCreateBoxCommand, u8"test_createbox")

  public:
    String group() const override
    {
        return u8"测试";
    }

    String description() const override
    {
        return u8"测试协程命令：按长宽高或两个对角点建盒子，缺的再询问";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    std::vector<vn::appfw::CommandParameterSet> parameterSets() const override;

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override;
};

} // namespace vn::test_plugin
