#pragma once

#include "di_global.hpp"

#include <functional>
#include <utility>

#include <vine/Ptr.hpp>
#include <vine/Type.hpp>

#include <vine/di/ServiceBase.hpp>

#include "Lifetime.hpp"

VN_DI_NS_BEGIN

class Container;

/**
 * @brief Factory callback that creates a service instance.
 *
 * @details
 * - The factory runs inside a resolve() call and may resolve dependencies through @p container.
 * - The returned instance must be kind of @p type, the resolution target; resolve() throws when the factory returns
 *   anything else.
 * - A factory with no instance to provide may return an empty handle; resolve() then answers an empty handle too.
 *
 * @param type Resolution target the factory is asked to create: the impl type when one is set, otherwise the service
 *             type.
 * @param container The container being resolved, so the factory can resolve dependencies.
 * @return A newly created instance kind of @p type, or an empty handle when there is none to provide.
 */
using InstanceFactory = std::function<sptr<ServiceBase>(TypeId, Container&)>;

/**
 * @brief Describes how to provide a service: a pre-set instance, an instance factory, or a mapping to an impl type.
 *
 * @details
 * - A Registration is created with the fluent create<T>() factory and configured with chaining setters that return
 *   the Registration itself.
 * - It is a copyable value type and is stored inside the container.
 * - A registration with none of instance(), instanceFactory() and impl() set has no provider and is refused by
 *   Container::add().
 */
class VN_DI_API Registration final {

  private:
    /**
     * @brief Creates a registration keyed by the given service type.
     *
     * @param type Service type; must be non-null.
     * @throws vn::Exception with ARGUMENT_NULL when type is null.
     */
    Registration(TypeId type);

  public:
    /**
     * @brief Provides a pre-built singleton instance.
     *
     * @details
     * - The container shares ownership of @p inst through the handle, and a non-empty instance forces the lifetime to
     *   Singleton.
     * - An empty handle clears the pre-set instance and leaves the lifetime unchanged.
     *
     * @param inst Instance to serve; must be kind of the service type.
     * @return *this for chaining.
     * @throws vn::Exception with INVALID_ARGUMENTS when inst is not kind of the service type.
     */
    Registration& instance(sptr<ServiceBase> inst);

    /**
     * @brief Returns the pre-set instance.
     *
     * @return The pre-set instance, or an empty handle when none was set.
     */
    sptr<ServiceBase> instance() const
    {
        return inst_;
    }

    /**
     * @brief Sets the factory used to create service instances.
     *
     * @param fac Factory callback; replaces any previously set factory.
     * @return *this for chaining.
     */
    Registration& instanceFactory(InstanceFactory fac)
    {
        inst_fac_ = std::move(fac);
        return *this;
    }

    /**
     * @brief Returns the instance factory.
     *
     * @return The factory callback, borrowed; an empty callback when none was set.
     */
    const InstanceFactory& instanceFactory() const
    {
        return inst_fac_;
    }

    /**
     * @brief Maps the service to its concrete implementation type.
     *
     * @details
     * - The impl type is the registration's resolution target: an instance factory receives it, a registration
     *   without a factory chains to the impl type's own registration, and resolve() checks the created instance
     *   against it.
     * - It must be kind of the service type and must not be the service type itself.
     *
     * @param type Implementation type; a strict subtype of the service type.
     * @return *this for chaining.
     * @throws vn::Exception with ARGUMENT_NULL when @p type is null.
     * @throws vn::Exception with INVALID_ARGUMENTS when @p type is the service type or is not kind of it.
     */
    Registration& impl(TypeId type);

    /**
     * @brief Returns the mapped implementation type.
     *
     * @return The implementation type, or nullptr when not set.
     */
    TypeId impl() const
    {
        return service_impl_type_;
    }

    /**
     * @brief Sets the instance lifetime.
     *
     * @param lt Lifetime; Singleton caches the instance, Transient re-creates it.
     * @return *this for chaining.
     * @throws vn::Exception with INVALID_ARGUMENTS when a pre-set instance is held and @p lt is Transient (a pre-set
     *         instance is always a singleton).
     */
    Registration& lifetime(Lifetime lt);

    /**
     * @brief Returns the effective instance lifetime.
     *
     * @return The configured lifetime (Transient by default; Singleton when a pre-set instance is held).
     */
    Lifetime lifetime() const
    {
        return lifetime_;
    }

    /**
     * @brief Returns the service type this registration is keyed by.
     *
     * @return The service type.
     */
    TypeId serviceType() const
    {
        return service_type_;
    }

    /**
     * @brief Reports whether the registration carries a provider.
     *
     * @return true when at least one of instance(), instanceFactory() and impl() is set; false for a bare
     *         create<T>() value.
     */
    bool hasProvider() const
    {
        return inst_ != nullptr || static_cast<bool>(inst_fac_) || service_impl_type_ != nullptr;
    }

  public:
    /**
     * @brief Creates a registration for T from its runtime type.
     *
     * @tparam T Service type; must derive from ServiceBase and carry its own runtime type metadata.
     * @return A registration for T with no provider yet.
     */
    template <ServiceBased T>
    static Registration create();

  private:
    TypeId            service_type_{};
    TypeId            service_impl_type_{};
    sptr<ServiceBase> inst_;
    InstanceFactory   inst_fac_;
    Lifetime          lifetime_ = Lifetime::Transient;
};

template <ServiceBased T>
Registration Registration::create()
{
    return Registration(T::desc());
}

VN_DI_NS_END
