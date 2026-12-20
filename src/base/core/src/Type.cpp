#include <vine/Type.hpp>

#include <algorithm>
#include <mutex>
#include <set>
#include <stdexcept>
#include <typeinfo>

#if defined(__GNUC__)
#    include <cxxabi.h>
#endif

VN_CORE_NS_BEGIN

namespace
{

std::set<Type*> s_types;
std::mutex      s_types_mutex;

#if defined(_MSC_VER)
bool parse_type_info_msvc(const std::type_info& c_type, String& name, String& ns, String& full_name)
{
    auto n    = c_type.name();
    full_name = String::fromLocal8Bit(n);
    full_name = full_name.substr(6);
    auto idx  = full_name.rfind(u8"::");
    name      = full_name.substr(idx + 2);
    ns        = full_name.substr(0, idx);
    return true;
}
#endif

#if defined(__GNUC__)
// clang defines __GNUC__ as well, so this is used for both GCC and clang
bool parse_type_info_gnuc(const std::type_info& c_type, String& name, String& ns, String& full_name)
{
    int   status;
    char* demangled = abi::__cxa_demangle(c_type.name(), nullptr, nullptr, &status);

    if (status != 0)
        return false;

    full_name = reinterpret_cast<char8_t*>(demangled);
    free(demangled);

    size_t pos = full_name.rfind(u8"::");

    if (pos == -1) {
        name = full_name;
    }
    else {
        ns   = full_name.substr(0, pos);
        name = full_name.substr(pos + 2);
    }

    return true;
}
#endif

} // namespace

Type::Type(const std::type_info& c_type, const Type* parent, TypeKind kind, std::vector<const Type*> interfaces, RegisteredTag)
  : c_type_(c_type)
  , parent_(parent)
  , kind_(kind)
  , interfaces_(std::move(interfaces))
{
    auto is_ok = false;

#if defined(_MSC_VER)
    is_ok = parse_type_info_msvc(c_type, name_, ns_, full_name_);
#elif defined(__GNUC__)
    is_ok = parse_type_info_gnuc(c_type, name_, ns_, full_name_);
#else
#    error "Unsupported compiler"
#endif

    if (!is_ok) {
        throw std::runtime_error("Runtime error.");
    }
}

const Type* Type::obtain(const std::type_info& c_type, const Type* parent, TypeKind kind, std::vector<const Type*> interfaces)
{
    // One lock spans the lookup, the construction and the insert: two images reaching their first desc() at the same
    // moment register once, and the loser answers with the winner's descriptor instead of discovering a duplicate.
    std::lock_guard<std::mutex> lock(s_types_mutex);

    if (Type* existing = findRegistered(c_type)) {
        return existing;
    }

    auto* created = new Type(c_type, parent, kind, std::move(interfaces), RegisteredTag{});
    s_types.insert(created);
    return created;
}

Type::~Type()
{
    {
        std::lock_guard<std::mutex> lock(s_types_mutex);
        s_types.erase(this);
    }
}

bool Type::isSubclassOf(const Type* cls) const noexcept
{
    if (cls == nullptr)
        return false;

    auto self = this;
    do {
        if (self == cls)
            return true;
        self = self->parent_;
    }
    while (self);
    return false;
}

bool Type::implements(const Type* itf) const noexcept
{
    if (itf == nullptr || !itf->isInterface())
        return false;

    // A derived class implements every interface its class parents implement: the descriptor chain states the class
    // relationship, so each descriptor lists only the interfaces its own class adds (Box does not repeat Shape's
    // INameable). The pending set therefore starts with this descriptor's interfaces and every class parent's.
    std::vector<const Type*> pending;
    for (const Type* self = this; self != nullptr; self = self->parent_) {
        pending.insert(pending.end(), self->interfaces_.begin(), self->interfaces_.end());
    }
    std::vector<const Type*> visited;

    while (!pending.empty()) {
        const Type* t = pending.back();
        pending.pop_back();

        if (t == itf)
            return true;

        if (std::find(visited.begin(), visited.end(), t) != visited.end())
            continue;
        visited.push_back(t);

        pending.insert(pending.end(), t->interfaces_.begin(), t->interfaces_.end());
    }
    return false;
}

bool Type::isKindOf(const Type* type) const noexcept
{
    return isSubclassOf(type) || implements(type);
}

bool Type::operator==(const Type& right) const noexcept
{
    return c_type_ == right.c_type_;
}

bool Type::operator!=(const Type& right) const noexcept
{
    return !(*this == right);
}

Type* Type::findRegistered(const std::type_info& c_type) noexcept
{
    auto it = std::find_if(s_types.begin(), s_types.end(), [&c_type](Type* c) { return c->c_type_ == c_type; });
    return it == s_types.end() ? nullptr : *it;
}

Type* Type::get(const std::type_info& c_type)
{
    std::lock_guard<std::mutex> lock(s_types_mutex);
    return findRegistered(c_type);
}

Type* Type::get(const String& full_name)
{
    std::lock_guard<std::mutex> lock(s_types_mutex);
    auto                        it = std::find_if(s_types.begin(), s_types.end(), [&full_name](Type* c) { return c->full_name_ == full_name; });
    if (it == s_types.end())
        return nullptr;
    return *it;
}

VN_CORE_NS_END
