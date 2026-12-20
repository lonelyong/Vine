#pragma once

#include "di_global.hpp"

#include <concepts>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>

VN_DI_NS_BEGIN

/**
 * @brief Common Object-based base class for DI services.
 *
 * @details
 * - Derives from Object, so a service carries a runtime descriptor and the container can hold it type-erased as
 *   sptr<ServiceBase>.
 * - A concrete service declares its own descriptor with VN_OBJECT_META_DECL (or VN_OBJECT_META for a header-only
 *   type); without it, T::desc() names ServiceBase's descriptor and a registration would be keyed by the base.
 */
class VN_DI_API ServiceBase : public Object {
    VN_OBJECT_META_DECL

  public:
    ServiceBase()          = default;
    virtual ~ServiceBase() = default;
};

/**
 * @brief Constrains a DI service type: a type publicly derived from ServiceBase.
 *
 * @details
 * - Registration::create<T>() and Container::resolve<T>() key the lookup by T::desc(), so T must carry its own
 *   runtime type metadata (see ServiceBase).
 */
template <typename T>
concept ServiceBased = std::derived_from<T, ServiceBase>;

VN_DI_NS_END
