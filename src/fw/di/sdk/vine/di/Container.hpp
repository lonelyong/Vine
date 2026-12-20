#pragma once
#include "di_global.hpp"

#include <memory>

#include <vine/di/ServiceBase.hpp>
#include <vine/Ptr.hpp>

VN_DI_NS_BEGIN

class Registration;

/**
 * @brief Dependency injection container.
 *
 * @details
 * - Holds one Registration per service type and resolves a service on demand.
 * - A registration is served through one provider, tried in this order: a pre-set instance; an instance factory,
 *   which receives the resolution target (the impl type when set, otherwise the service type); a chained resolution
 *   of the impl type's own registration. A provider that answers nothing (a factory returning an empty handle, or an
 *   impl chain that reaches no registration) gives an empty handle.
 * - The resolved instance must be kind of the resolution target: a factory that returns anything else and a
 *   dependency cycle throw vn::Exception instead of returning an empty handle.
 * - A singleton is cached after its first creation; a transient instance is re-created on every resolve call.
 * - The container is Qt-free and depends only on the core runtime type system (Type / ServiceBase / sptr). resolve()
 *   returns a shared handle: the container keeps pre-set and singleton instances alive through its registrations and
 *   cache, and a transient instance is returned as the caller's own handle.
 *
 * @note Not synchronized: register during startup, resolve on the thread that owns the container, and share
 *       resolved handles otherwise. resolve() mutates the singleton cache and the cycle guard, so it is not const.
 */
class VN_DI_API Container {

  public:
    /**
     * @brief Creates an empty container.
     */
    Container();

    /**
     * @brief Destroys the container and releases the singleton instances it owns.
     */
    ~Container();

    /**
     * @brief A container is one set of registrations and one cache: a copy would duplicate that state and a move
     *        is not offered, so both are deleted.
     */
    Container(const Container&)            = delete;
    Container& operator=(const Container&) = delete;
    Container(Container&&)                 = delete;
    Container& operator=(Container&&)      = delete;

  public:
    /**
     * @brief Registers a service descriptor.
     *
     * @param reg Registration to add; hasProvider() must be true.
     * @throws vn::Exception with INVALID_ARGUMENTS when the registration has no provider.
     * @throws vn::Exception with ITEM_ALREADY_EXISTS when the service type is already registered.
     */
    void add(const Registration& reg);

    /**
     * @brief Resolves the service registered for the given type.
     *
     * @details
     * - A pre-set instance or a cached singleton is returned as is; otherwise the instance is created through the
     *   factory or by chaining to the impl type's registration.
     * - The result is checked once, at this exit, against the resolution target (the impl type when set, otherwise
     *   @p type), so a factory must return an instance kind of the target type and a chained resolution needs no
     *   check of its own.
     *
     * @param type Service type; must be non-null.
     * @return The resolved service instance, or an empty handle when @p type is not registered or its provider
     *         answers nothing.
     * @throws vn::Exception with ARGUMENT_NULL when @p type is null.
     * @throws vn::Exception with INVALID_OPERATION when a dependency cycle is detected or the resolved instance is
     *         not kind of the resolution target.
     */
    sptr<ServiceBase> resolve(TypeId type);

    /**
     * @brief Resolves the service registered for T.
     *
     * @details
     * - The lookup is keyed by T::desc(); the kind test already done by resolve(TypeId) covers T, so no second
     *   type test is made here.
     *
     * @tparam T Service type; must derive from ServiceBase and carry its own runtime type metadata.
     * @return The resolved service instance cast to T, or an empty handle.
     * @throws vn::Exception with INVALID_OPERATION when resolve(TypeId) reports a dependency cycle or an instance
     *         not kind of T.
     */
    template <ServiceBased T>
    sptr<T> resolve();

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

template <ServiceBased T>
sptr<T> Container::resolve()
{
    // resolve(TypeId) checked the instance is kind of T::desc(); a static cast shares the handle with no second test.
    return vn::static_pointer_cast<T>(resolve(T::desc()));
}

VN_DI_NS_END
