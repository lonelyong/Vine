#include "HelloCommand.hpp"

#include <QMessageBox>

namespace vn::test_plugin
{

VN_OBJECT_META_IMPL(HelloCommand, vn::appfw::Command)

vn::async::Task<vn::appfw::CommandResult> HelloCommand::execute(vn::appfw::CommandExecutionContext* context)
{
    (void)context;
    QMessageBox::information(nullptr, QStringLiteral("测试插件"), QStringLiteral("Hello from test_plugin!"));
    co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
}

} // namespace vn::test_plugin
