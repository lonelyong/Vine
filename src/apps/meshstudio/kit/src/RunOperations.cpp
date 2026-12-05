#include <meshstudio/kit/Operations.hpp>

#include <cstddef>
#include <string>

namespace meshstudio::kit
{

OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations, const OperationContext& context)
{
    OperationResult result;
    result.ok          = true;
    result.implemented = true;
    result.changed     = false;

    // The chain is ONE scale: step `index` of `count` owns the band [index/count, (index+1)/count], so a fraction the
    // whole caller observes never goes backwards when the next step starts again from zero.
    const double band = operations.empty() ? 1.0 : 1.0 / static_cast<double>(operations.size());
    for (std::size_t index = 0; index < operations.size(); ++index) {
        const Operation* operation = operations[index];
        if (operation == nullptr) {
            result.ok      = false;
            result.message = vn::String(u8"operation ") + vn::String::fromUtf8(std::to_string(index).c_str()) + vn::String(u8" is null");
            return result;
        }

        OperationContext step_context;
        step_context.cancel = context.cancel;
        if (context.progress) {
            const double base     = static_cast<double>(index) * band;
            step_context.progress = [outer = context.progress, base, band](double fraction) { outer(base + fraction * band); };
        }

        const OperationResult step = operation->apply(model, step_context);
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
        context.report(static_cast<double>(index + 1) * band);

        // A cancelled step reports ok with changed == false; the chain ends there because the caller asked to stop.
        if (context.isCancelled()) {
            result.message = step.message;
            return result;
        }
    }
    context.report(1.0);
    return result;
}

OperationResult runOperations(vn::models::Model& model, std::span<const Operation* const> operations)
{
    return runOperations(model, operations, OperationContext{});
}

} // namespace meshstudio::kit
