#include <vine/di/Registration.hpp>

#include <utility>

#include <vine/Exception.hpp>

VN_DI_NS_BEGIN

Registration::Registration(TypeId type)
{
    VN_CHECK_NULL_THROW(type);
    service_type_ = type;
}

Registration& Registration::instance(sptr<ServiceBase> inst)
{
    // The instance must be kind of the service type it will answer for.
    if (inst != nullptr && !inst->isKindOf(service_type_)) {
        throw vn::Exception(vn::Exception::INVALID_ARGUMENTS, u8"The instance is not kind of the service type.");
    }
    inst_ = std::move(inst);
    if (inst_ != nullptr) {
        lifetime_ = Lifetime::Singleton; // A pre-set instance is shared unchanged, so it is always a singleton.
    }
    return *this;
}

Registration& Registration::impl(TypeId type)
{
    VN_CHECK_NULL_THROW(type);
    // A self mapping is redundant with a factory and a cycle without one; any non-subtype would break the
    // service-type guarantee.
    if (type == service_type_ || !type->isKindOf(service_type_)) {
        throw vn::Exception(vn::Exception::INVALID_ARGUMENTS, u8"The impl type must be a strict subtype of the service type.");
    }
    service_impl_type_ = type;
    return *this;
}

Registration& Registration::lifetime(Lifetime lt)
{
    // A pre-set instance is served unchanged, so a Transient lifetime contradicts it instead of hinting a cache.
    if (inst_ != nullptr && lt != Lifetime::Singleton) {
        throw vn::Exception(vn::Exception::INVALID_ARGUMENTS, u8"A pre-set instance cannot have a Transient lifetime.");
    }
    lifetime_ = lt;
    return *this;
}

VN_DI_NS_END
