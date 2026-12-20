#include <gtest/gtest.h>

#include <type_traits>

#include <vine/Object.hpp>
#include <vine/Ptr.hpp>
#include <vine/Exception.hpp>
#include <vine/di/Container.hpp>
#include <vine/di/Registration.hpp>

using vn::sptr;
using vn::TypeId;
using vn::di::Container;
using vn::di::Lifetime;
using vn::di::Registration;
using vn::di::ServiceBase;

namespace
{

static_assert(std::is_base_of_v<vn::Object, ServiceBase>,
              "ServiceBase is a vn::Object: the container answers services by runtime type (isKindOf / TypeId)");
static_assert(!std::is_base_of_v<vn::Object, Container>,
              "Container is a registry, not an Object/ServiceBase: nothing resolves it as a service");

class DiServiceBase : public ServiceBase {
    VN_OBJECT_META_DECL
};

class DiServiceA : public DiServiceBase {
    VN_OBJECT_META_DECL
  public:
    DiServiceA() = default;
};

class DiServiceB : public DiServiceBase {
    VN_OBJECT_META_DECL
  public:
    DiServiceB() = default;
};

VN_OBJECT_META_IMPL(DiServiceBase, ServiceBase)
VN_OBJECT_META_IMPL(DiServiceA, DiServiceBase)
VN_OBJECT_META_IMPL(DiServiceB, DiServiceBase)

sptr<ServiceBase> makeServiceA(TypeId, Container&)
{
    return sptr<ServiceBase>(vn::make_shared<DiServiceA>());
}

} // namespace

TEST(DiTest, SingletonFactoryReturnsSameInstance)
{
    Container c;
    c.add(Registration::create<DiServiceA>().lifetime(Lifetime::Singleton).instanceFactory(makeServiceA));

    sptr<ServiceBase> a1 = c.resolve(DiServiceA::desc());
    sptr<ServiceBase> a2 = c.resolve(DiServiceA::desc());
    ASSERT_NE(a1, nullptr);
    EXPECT_EQ(a1, a2);
}

TEST(DiTest, TransientFactoryReturnsNewInstance)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory(makeServiceA));

    const sptr<DiServiceA> a1 = c.resolve<DiServiceA>();
    const sptr<DiServiceA> a2 = c.resolve<DiServiceA>();
    ASSERT_NE(a1.get(), nullptr);
    ASSERT_NE(a2.get(), nullptr);
    EXPECT_NE(a1.get(), a2.get());
}

TEST(DiTest, PresetInstanceIsSingletonAndValidated)
{
    Container          c;
    const auto         preset = vn::make_shared<DiServiceA>();
    const Registration reg    = Registration::create<DiServiceA>().instance(preset);
    EXPECT_EQ(reg.lifetime(), Lifetime::Singleton);
    c.add(reg);
    EXPECT_EQ(c.resolve(DiServiceA::desc()), preset);
    EXPECT_EQ(c.resolve(DiServiceA::desc()), c.resolve(DiServiceA::desc()));

    // A mismatched instance type is rejected at registration time.
    EXPECT_THROW(Registration::create<DiServiceA>().instance(vn::make_shared<DiServiceB>()), vn::Exception);
}

TEST(DiTest, UnregisteredTypeResolvesNull)
{
    Container c;
    EXPECT_EQ(c.resolve(DiServiceA::desc()), nullptr);
}

TEST(DiTest, ImplTargetPassedToFactory)
{
    Container c;
    c.add(Registration::create<DiServiceBase>().impl(DiServiceA::desc()).instanceFactory([](TypeId target, Container&) {
        EXPECT_EQ(target, DiServiceA::desc());
        return sptr<ServiceBase>(vn::make_shared<DiServiceA>());
    }));

    const sptr<ServiceBase> s = c.resolve(DiServiceBase::desc());
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->isKindOf(DiServiceBase::desc()));
}

TEST(DiTest, ImplChainedResolution)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory(makeServiceA));
    c.add(Registration::create<DiServiceBase>().impl(DiServiceA::desc()));

    const sptr<ServiceBase> s = c.resolve(DiServiceBase::desc());
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->isKindOf(DiServiceBase::desc()));
}

TEST(DiTest, ImplWithoutFactoryOrRegistrationResolvesNull)
{
    Container c;
    c.add(Registration::create<DiServiceBase>().impl(DiServiceA::desc())); // DiServiceA is never registered.
    EXPECT_EQ(c.resolve(DiServiceBase::desc()), nullptr);
}

TEST(DiTest, SingletonImplChainCachesTheChainedInstance)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory(makeServiceA));
    c.add(Registration::create<DiServiceBase>().impl(DiServiceA::desc()).lifetime(Lifetime::Singleton));

    const sptr<ServiceBase> s1 = c.resolve(DiServiceBase::desc());
    const sptr<ServiceBase> s2 = c.resolve(DiServiceBase::desc());
    ASSERT_NE(s1, nullptr);
    EXPECT_EQ(s1, s2);
}

TEST(DiTest, ImplMustBeAKindOfTheServiceType)
{
    EXPECT_THROW(Registration::create<DiServiceA>().impl(DiServiceA::desc()), vn::Exception);    // Self mapping.
    EXPECT_THROW(Registration::create<DiServiceA>().impl(DiServiceBase::desc()), vn::Exception); // Base, not a subtype.
    EXPECT_THROW(Registration::create<DiServiceA>().impl(DiServiceB::desc()), vn::Exception);    // Sibling.
    EXPECT_THROW(Registration::create<DiServiceA>().impl(nullptr), vn::Exception);               // Null.
}

TEST(DiTest, FactoryReturningAnotherTypeThrows)
{
    Container c;
    c.add(Registration::create<DiServiceB>().instanceFactory(makeServiceA));

    EXPECT_THROW(c.resolve(DiServiceB::desc()), vn::Exception);
}

TEST(DiTest, FactoryResultMustBeKindOfTheImplType)
{
    Container c;
    c.add(Registration::create<DiServiceBase>().impl(DiServiceA::desc()).instanceFactory(
        [](TypeId, Container&) { return sptr<ServiceBase>(vn::make_shared<DiServiceB>()); }));

    // DiServiceB is kind of the service type but not of the declared impl type DiServiceA, the resolution target.
    EXPECT_THROW(c.resolve(DiServiceBase::desc()), vn::Exception);
}

TEST(DiTest, FactoryReturningEmptyResolvesToEmpty)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory([](TypeId, Container&) { return sptr<ServiceBase>(); }));
    EXPECT_EQ(c.resolve(DiServiceA::desc()), nullptr);
}

TEST(DiTest, FactoryMayRegisterAnotherServiceDuringResolve)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory([](TypeId, Container& self) {
        self.add(Registration::create<DiServiceB>().instance(vn::make_shared<DiServiceB>()));
        return sptr<ServiceBase>(vn::make_shared<DiServiceA>());
    }));

    EXPECT_NE(c.resolve(DiServiceA::desc()), nullptr);
    EXPECT_NE(c.resolve(DiServiceB::desc()), nullptr);
}

TEST(DiTest, CyclicFactoryResolutionThrows)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory([](TypeId, Container& self) {
        return sptr<ServiceBase>(self.resolve<DiServiceB>());
    }));
    c.add(Registration::create<DiServiceB>().instanceFactory([](TypeId, Container& self) {
        return sptr<ServiceBase>(self.resolve<DiServiceA>());
    }));

    EXPECT_THROW(c.resolve<DiServiceA>(), vn::Exception);
}

TEST(DiTest, FailedResolutionUnwindsTheCycleGuard)
{
    Container c;
    bool      first_call = true;
    c.add(Registration::create<DiServiceA>().instanceFactory([&first_call](TypeId, Container&) -> sptr<ServiceBase> {
        if (first_call) {
            first_call = false;
            throw vn::Exception(vn::Exception::INVALID_OPERATION);
        }
        return sptr<ServiceBase>(vn::make_shared<DiServiceA>());
    }));

    EXPECT_THROW(c.resolve<DiServiceA>(), vn::Exception);
    // The failed resolution popped the service type, so the next resolve tries the factory again instead of
    // reporting a cycle.
    EXPECT_NE(c.resolve<DiServiceA>(), nullptr);
}

TEST(DiTest, PresetInstanceRejectsTransientLifetime)
{
    const auto instance = vn::make_shared<DiServiceA>();
    EXPECT_THROW(Registration::create<DiServiceA>().instance(instance).lifetime(Lifetime::Transient), vn::Exception);
    EXPECT_NO_THROW(Registration::create<DiServiceA>().instance(instance).lifetime(Lifetime::Singleton));

    // Setting the lifetime first is overridden by the instance, which is inherently a singleton.
    const Registration reg = Registration::create<DiServiceA>().lifetime(Lifetime::Transient).instance(instance);
    EXPECT_EQ(reg.lifetime(), Lifetime::Singleton);
}

TEST(DiTest, DuplicateRegistrationThrows)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instance(vn::make_shared<DiServiceA>()));
    EXPECT_THROW(c.add(Registration::create<DiServiceA>().instanceFactory(makeServiceA)), vn::Exception);
}

TEST(DiTest, EmptyRegistrationThrows)
{
    Container c;
    EXPECT_THROW(c.add(Registration::create<DiServiceA>()), vn::Exception);
}

TEST(DiTest, RegistrationReportsWhetherItHasAProvider)
{
    EXPECT_FALSE(Registration::create<DiServiceA>().hasProvider());
    EXPECT_TRUE(Registration::create<DiServiceA>().instanceFactory(makeServiceA).hasProvider());
    EXPECT_TRUE(Registration::create<DiServiceBase>().impl(DiServiceA::desc()).hasProvider());
    EXPECT_TRUE(Registration::create<DiServiceA>().instance(vn::make_shared<DiServiceA>()).hasProvider());
}

TEST(DiTest, NullTypeResolveThrows)
{
    Container c;
    EXPECT_THROW(c.resolve(nullptr), vn::Exception);
}
