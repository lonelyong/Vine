#pragma once
#include "appfw_global.hpp"

#include <memory>

#include <vine/di/Registration.hpp>
#include <vine/di/ServiceBase.hpp>
#include <vine/Ptr.hpp>

VN_APPFW_NS_BEGIN

/**
 * @brief Service registry of one application: the DI container's public face.
 *
 * Application holds the single instance (Application::serviceManager()).
 *
 * @note Not synchronized: register during startup and resolve from the thread that owns the host's state.
 */
class VN_APPFW_API ServiceManager {

  public:
    /**
     * @brief Creates an empty service registry.
     */
    ServiceManager();
    /**
     * @brief Destroys the registry and releases the singleton services it holds.
     */
    ~ServiceManager();

  public:
    /**
     * @brief Registers a service and returns this manager for chaining.
     *
     * @details
     * - The registration is copied into the container; the caller keeps its own value.
     * - Registering the same service type twice is the container's rule, not the manager's (see di::Container).
     *
     * @param reg Registration to add.
     * @return This manager, borrowed; never null.
     */
    rptr<ServiceManager> registerService(const di::Registration& reg);

    /**
     * @brief Resolves a registered service by type.
     *
     * @param type Service type to resolve.
     * @return The service, sharing ownership with the container; an empty handle when no registration answers
     *         @p type.
     */
    sptr<vn::di::ServiceBase> service(TypeId type) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

VN_APPFW_NS_END
