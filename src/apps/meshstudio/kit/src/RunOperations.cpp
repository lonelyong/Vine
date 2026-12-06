#include <meshstudio/kit/Operations.hpp>

#include <cstddef>
#include <string>
#include <utility>

#include <vine/progress/ProgressScope.hpp>

namespace meshstudio::kit
{

OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations, vn::progress::ProgressRange progress)
{
    OperationResult result;
    result.ok          = true;
    result.implemented = true;
    result.changed     = false;

    // The chain is ONE scale: one step per operation, so a fraction the caller observes never goes backwards when the
    // next step starts again from zero. An empty list has nothing to advance; the scope's clamped length completes the
    // range on destruction.
    vn::progress::ProgressScope scope(std::move(progress), {}, static_cast<double>(operations.size()));
    for (std::size_t index = 0; index < operations.size(); ++index) {
        const Operation* operation = operations[index];
        if (operation == nullptr) {
            result.ok      = false;
            result.message = vn::String(u8"operation ") + vn::String::fromUtf8(std::to_string(index).c_str()) + vn::String(u8" is null");
            return result;
        }

        // Each step owns its band: the range covers one operation's whole portion and is consumed by its own scope.
        const OperationResult step = operation->apply(model, scope.next(1.0));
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

        // A cancelled step reports ok with changed == false; the chain ends there because the caller asked to stop.
        if (scope.isCancelled()) {
            result.message = step.message;
            return result;
        }
    }
    return result;
}

OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations)
{
    return runOperations(model, operations, vn::progress::ProgressRange{});
}

} // namespace meshstudio::kit
