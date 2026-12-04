#include <vine/meshstudio/kit/Operations.hpp>

#include <cstddef>
#include <string>

namespace vn::meshstudio::kit
{

OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations)
{
    OperationResult result;
    result.ok          = true;
    result.implemented = true;
    result.changed     = false;

    for (std::size_t index = 0; index < operations.size(); ++index) {
        const Operation* operation = operations[index];
        if (operation == nullptr) {
            result.ok      = false;
            result.message = vn::String(u8"operation ") + vn::String::fromUtf8(std::to_string(index).c_str()) + vn::String(u8" is null");
            return result;
        }

        const OperationResult step = operation->apply(model);
        result.changed             = result.changed || step.changed;
        if (!step.implemented) {
            result.ok          = false;
            result.implemented = false;
            result.message     = operation->name() + vn::String(u8": ") + step.message;
            return result;
        }
        if (!step.ok) {
            result.ok      = false;
            result.message = operation->name() + vn::String(u8": ") + step.message;
            return result;
        }
    }
    return result;
}

} // namespace vn::meshstudio::kit
