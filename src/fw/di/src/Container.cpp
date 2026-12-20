#include <vine/di/Container.hpp>

#include <algorithm>
#include <unordered_map>
#include <vector>

#include <vine/Exception.hpp>
#include <vine/di/Registration.hpp>

VN_DI_NS_BEGIN

namespace
{

/**
 * @brief Keeps one service type on the container's active resolution stack for the scope of one resolve call.
 *
 * @details
 * - The stack holds every service type whose resolution has started and not finished, outermost first; a type
 *   already on it is a dependency cycle.
 * - Construction is the one place that tests the cycle and pushes the type, so the check and the stack contents
 *   cannot diverge.
 */
class ResolveScope final {
  public:
    /**
     * @brief Pushes a service type onto the active resolution stack.
     *
     * @param stack The container's active resolution stack.
     * @param type The service type whose resolution is starting.
     * @throws vn::Exception with INVALID_OPERATION when @p type is already on @p stack.
     */
    ResolveScope(std::vector<TypeId>& stack, TypeId type)
      : stack_(stack)
    {
        if (std::find(stack_.begin(), stack_.end(), type) != stack_.end()) {
            throw vn::Exception(vn::Exception::INVALID_OPERATION, u8"A cyclic service dependency was detected.");
        }
        stack_.push_back(type);
    }

    /**
     * @brief Pops the service type pushed by the constructor.
     */
    ~ResolveScope()
    {
        stack_.pop_back();
    }

    ResolveScope(const ResolveScope&)            = delete;
    ResolveScope& operator=(const ResolveScope&) = delete;

  private:
    std::vector<TypeId>& stack_; ///< The container stack this scope pushes to and pops from.
};

} // namespace

struct Container::Impl {
    /// Registration per service type; at most one per service type.
    std::unordered_map<TypeId, Registration> regs;
    /// Lazily created singleton instances, keyed by the service type that was resolved.
    std::unordered_map<TypeId, sptr<ServiceBase>> singletons;
    /// Service types whose resolution is in progress, outermost first; a repeated entry is a cycle.
    std::vector<TypeId> resolving;
};

Container::Container()
  : d(new Impl)
{}

Container::~Container() = default;

void Container::add(const Registration& reg)
{
    if (!reg.hasProvider()) {
        throw vn::Exception(vn::Exception::INVALID_ARGUMENTS, u8"The registration has no provider.");
    }
    const TypeId type = reg.serviceType();
    if (d->regs.contains(type)) {
        throw vn::Exception(vn::Exception::ITEM_ALREADY_EXISTS, u8"The service type is already registered.");
    }
    d->regs.emplace(type, reg);
}

sptr<ServiceBase> Container::resolve(TypeId type)
{
    VN_CHECK_NULL_THROW(type);

    const auto it = d->regs.find(type);
    if (it == d->regs.end())
        return sptr<ServiceBase>();

    const Registration& reg = it->second;

    // A pre-set instance is always a singleton owned by the registration.
    if (const sptr<ServiceBase> inst = reg.instance(); inst != nullptr)
        return inst;

    // Read everything a later step needs before user code runs: a factory may add registrations, which rehashes
    // regs and invalidates `reg`, and the factory being called must be a local copy of the std::function.
    const Lifetime        lifetime = reg.lifetime();
    const TypeId          impl     = reg.impl();
    const InstanceFactory factory  = reg.instanceFactory();

    // Return the cached singleton when it was created before.
    if (lifetime == Lifetime::Singleton) {
        const auto cached = d->singletons.find(type);
        if (cached != d->singletons.end())
            return cached->second;
    }

    // Entering a type whose resolution has not finished is a cycle, not a cache miss.
    const ResolveScope scope(d->resolving, type);

    // The concrete creation target is the impl type when set, otherwise the service type.
    const TypeId target = impl != nullptr ? impl : type;

    sptr<ServiceBase> created;
    if (factory) {
        // The factory receives the target type so one factory can create several implementations.
        created = factory(target, *this);
    }
    else if (impl != nullptr) {
        // No factory: the impl type's own registration creates the instance.
        created = resolve(impl);
    }

    if (created == nullptr)
        return created;

    // The result must satisfy the target's contract; this is the one exit where it is checked.
    if (!created->isKindOf(target)) {
        throw vn::Exception(vn::Exception::INVALID_OPERATION, u8"The resolved instance is not kind of the resolution target.");
    }

    // Cache singletons so later resolve calls return the same instance.
    if (lifetime == Lifetime::Singleton)
        d->singletons[type] = created;

    return created;
}

VN_DI_NS_END
