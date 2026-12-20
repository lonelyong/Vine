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

} // namespace

TEST(DiTest, SingletonFactoryReturnsSameInstance)
{
    Container c;
    c.add(Registration::create<DiServiceA>().lifetime(Lifetime::Singleton).instanceFactory(
        [](TypeId, Container&) { return sptr<ServiceBase>(vn::make_shared<DiServiceA>()); }));

    sptr<ServiceBase> a1 = c.resolve(DiServiceA::desc());
    sptr<ServiceBase> a2 = c.resolve(DiServiceA::desc());
    ASSERT_NE(a1, nullptr);
    EXPECT_EQ(a1, a2);
}

TEST(DiTest, TransientFactoryReturnsNewInstance)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instanceFactory(
        [](TypeId, Container&) { return sptr<ServiceBase>(vn::make_shared<DiServiceA>()); }));

    const sptr<DiServiceA> a1 = c.resolve<DiServiceA>();
    const sptr<DiServiceA> a2 = c.resolve<DiServiceA>();
    ASSERT_NE(a1.get(), nullptr);
    ASSERT_NE(a2.get(), nullptr);
    EXPECT_NE(a1.get(), a2.get());
}

TEST(DiTest, PresetInstanceIsSingletonAndValidated)
{
    Container      c;
    const auto     preset = vn::make_shared<DiServiceA>();
    c.add(Registration::create<DiServiceA>().instance(preset));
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
    c.add(Registration::create<DiServiceA>().impl(DiServiceBase::desc()).instanceFactory([](TypeId target, Container&) {
        EXPECT_EQ(target, DiServiceBase::desc());
        return sptr<ServiceBase>(vn::make_shared<DiServiceA>());
    }));

    const sptr<ServiceBase> s = c.resolve(DiServiceA::desc());
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->isKindOf(DiServiceBase::desc()));
}

TEST(DiTest, ImplChainedResolution)
{
    Container c;
    c.add(Registration::create<DiServiceBase>().instanceFactory(
        [](TypeId, Container&) { return sptr<ServiceBase>(vn::make_shared<DiServiceA>()); }));
    c.add(Registration::create<DiServiceB>().impl(DiServiceBase::desc()));

    const sptr<ServiceBase> s = c.resolve(DiServiceB::desc());
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->isKindOf(DiServiceBase::desc()));
}

TEST(DiTest, ImplWithoutFactoryOrRegistrationResolvesNull)
{
    Container c;
    c.add(Registration::create<DiServiceB>().impl(DiServiceA::desc())); // DiServiceA is never registered.
    EXPECT_EQ(c.resolve(DiServiceB::desc()), nullptr);
}

TEST(DiTest, DuplicateRegistrationThrows)
{
    Container c;
    c.add(Registration::create<DiServiceA>().instance(vn::make_shared<DiServiceA>()));
    EXPECT_THROW(c.add(Registration::create<DiServiceA>().instanceFactory(
                     [](TypeId, Container&) { return sptr<ServiceBase>(vn::make_shared<DiServiceA>()); })),
                 vn::Exception);
}

TEST(DiTest, EmptyRegistrationThrows)
{
    Container c;
    EXPECT_THROW(c.add(Registration::create<DiServiceA>()), vn::Exception);
}
