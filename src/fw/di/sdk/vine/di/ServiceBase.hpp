#pragma once

#include "di_global.hpp"

#include <vine/Ptr.hpp>
#include <vine/Object.hpp>

VN_DI_NS_BEGIN

/**
 * @brief Common Object-based base class for DI services.
 *
 * Provides RTTI (via Object) so the container can own services type-erased with
 * sptr<ServiceBase>. Concrete services derive from this class.
 */
class VN_DI_API ServiceBase : public Object {
    VN_OBJECT_META_DECL

  public:
    ServiceBase()          = default;
    virtual ~ServiceBase() = default;
};

VN_DI_NS_END
