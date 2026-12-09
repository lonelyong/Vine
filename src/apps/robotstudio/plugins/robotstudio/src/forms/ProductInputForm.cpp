#include "ProductInputForm.hpp"

#include <utility>
#include <vector>

#include <vine/appfw/CommandAvailability.hpp>
#include <vine/appfw/CommandDeclaration.hpp>
#include <vine/robotics/workcell/Device.hpp>
#include <vine/robotics/workcell/Link.hpp>
#include <vine/robotics/workcell/SceneObject.hpp>
#include <vine/robotics/workcell/Workcell.hpp>

#include <robotstudio/kit/Chain.hpp>

#include "DeviceDocument.hpp"
#include "WorkcellDocument.hpp"

namespace robotstudio
{

VN_OBJECT_META_IMPL(ProductInputForm, vn::appfw::gui::CommandParameterDialog)

ProductInputForm::ProductInputForm(const vn::appfw::CommandInputRequest& request)
  : vn::appfw::gui::CommandParameterDialog(nullptr)
  , target_(request.target)
{
    // The declaration is COPIED: the request borrows the collector's local table, and the rows are built from this copy
    // right here - so the names below are read while the target is still the one the dispatch resolved (C38).
    const std::vector<vn::appfw::CommandParameterSet> sets(request.sets.begin(), request.sets.end());
    setDeclaration(request.title, sets);
}

ProductInputForm::~ProductInputForm() = default;

std::vector<vn::String> ProductInputForm::objectNames() const
{
    std::vector<vn::String> names;

    if (auto* document = dynamic_cast<WorkcellDocument*>(target_.document); document != nullptr) {
        if (const vn::raw_ptr<vn::robotics::workcell::Workcell> cell = document->workcell(); cell != nullptr) {
            for (const vn::raw_ptr<vn::robotics::workcell::SceneObject> object : cell->objects()) {
                if (object != nullptr) {
                    names.push_back(object->name());
                }
            }
        }
        return names;
    }

    if (auto* document = dynamic_cast<DeviceDocument*>(target_.document); document != nullptr) {
        if (auto* device = document->device(); device != nullptr) {
            // Chain order, the order the builder's own list shows: a link is read from the base outwards, so a father
            // always precedes the children it can carry.
            const auto links = device->links();
            for (const robotstudio::kit::ChainLink& entry : robotstudio::kit::deviceChain(*device)) {
                if (entry.link_index < links.size() && links[entry.link_index] != nullptr) {
                    names.push_back(links[entry.link_index]->name());
                }
            }
        }
    }

    return names;
}

} // namespace robotstudio
