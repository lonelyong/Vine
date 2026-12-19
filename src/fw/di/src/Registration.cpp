#include <vine/Ptr.hpp>
#include <vine/di/Registration.hpp>

#include <vine/Exception.hpp>

VN_DI_NS_BEGIN

Registration::Registration(TypeId type)
{
    VN_CHECK_NULL_THROW(type);
    service_type_ = type;
}

Registration& Registration::instance(sptr<ServiceBase> inst)
{
    // Reject an instance that is not derived from the service type.
    if (inst != nullptr && !inst->isKindOf(service_type_)) {
        throw vn::Exception(vn::Exception::INVALID_ARGUMENTS, u8"The 'inst' is not kind of the service type.");
    }
    inst_     = std::move(inst);     // The registration shares ownership through the handle.
    lifetime_ = Lifetime::Singleton; // A pre-set instance is inherently shared.
    return *this;
}

VN_DI_NS_END
