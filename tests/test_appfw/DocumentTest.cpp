// DocumentTest.cpp
//
// 文档模型的第一层：身份、生命周期、当前选择。全在 core（无 Qt、无 UI、无渲染），所以一个无头宿主就够把它钉死。
// 五条语义（见 .ai/design/appfw-document-model.md）：
//   ① 类型注册：一个 id 一个类型，重名拒绝（不悄悄换工厂）；空 id / 空工厂拒绝。
//   ② 创建：注册过的 id 能建；未注册、工厂返回空、工厂返回的文档报的是别的类型 —— 一律拒；**创建不动 current**。
//   ③ 当前切换：只接受本管理器拥有的文档（nullptr = 没有）；值没变就不发事件。
//   ④ 关闭：先问 close gate、再问 canClose()；canClose() 拒绝时，应用安装的 close 问题（setCloseQuestion）可以
//      把它变成"存/放弃/取消"——问题与对话框都在宿主一侧。拒绝返回 CloseResult（closed() == false），且集合与
//      current 都不动（宿主可以存了再关）；覆写 canClose() 的类型脏也能关（"问不问用户"是宿主的事，不是框架的）。
//   ⑤ 关闭的次序与所有权：先出集合、再发事件（事件处理函数走 documents() 看到的是当下的集合）；事件期间对象
//      **还活着**（能读它的 typeId()/title()）；close() 返回时销毁。当前文档被关 ⇒ current 为空，且
//      current_changed(null) **先于** closed —— 宿主在 closed 里挑下一个当前文档，不会被随后那次通知覆盖。
//
// See .ai/design/appfw-document-model.md.

#include <gtest/gtest.h>

#include <filesystem>
#include <functional>
#include <utility>
#include <vector>

#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>

namespace
{

/**
 * @brief 用例用的文档类型：dirty 可设、能数出"析构过几次"，并且能在事件里被读。
 */
class TestDocument : public vn::appfw::Document {
  public:
    TestDocument(vn::String type_id, bool dirty, int* destroyed)
      : type_id_(std::move(type_id))
      , dirty_(dirty)
      , destroyed_(destroyed)
    {}

    ~TestDocument() override
    {
        if (destroyed_ != nullptr) {
            ++*destroyed_;
        }
    }

    vn::String typeId() const override
    {
        return type_id_;
    }

    vn::String title() const override
    {
        return u8"测试文档";
    }

    bool isDirty() const override
    {
        return dirty_;
    }

    void setDirty(bool dirty)
    {
        dirty_ = dirty;
    }

    /**
     * @brief 真实类型的打开器会调 setSource()（protected）；用例用它模拟那一步。
     */
    void adoptSource(vn::appfw::DocumentSource source)
    {
        setSource(std::move(source));
    }

  private:
    vn::String type_id_;
    bool       dirty_     = false;
    int*       destroyed_ = nullptr;
};

/**
 * @brief 一个"脏了也能关"的类型：只有它覆写 canClose()（基类的默认是 !isDirty()）。
 */
class AlwaysCloseableDocument : public TestDocument {
  public:
    using TestDocument::TestDocument;

    bool canClose() const override
    {
        return true;
    }
};

constexpr const char8_t* kType = u8"test";

/**
 * @brief 打开载荷：调用方与类型之间的**私有协议**。派生 Object 只为了一件事：它的 Type 就是登记用的键 （和 EventBus 的订阅同一形状），框架从不看内容。代价是它不再是聚合体（有虚函数），所以用例里的值构造 要么逐字段赋值、要么走下面的 makePayload()。
 */
struct TestPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    int        value = 0;
    vn::String locator; // 调用方带来的“地址”（真实场景里是 Vfs 的 locator 之类），空 = 没有。
};

/**
 * @brief 第二种载荷：用来钉“没人登记过这种载荷”。
 */
struct OtherPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    int id = 0;
};

/**
 * @brief 载荷也能派生：注册一种类型 = 接受它以及它的派生（和 EventBus 投递事件一个规矩）。
 */
struct BasePayload : public vn::Object {
    VN_OBJECT_META_DECL;

    int base = 0;
};

/**
 * @brief 更具体的载荷：基类打开器接得住它（拿到的是 `BasePayload&`），但**更具体的登记先试**。
 */
struct DerivedPayload : public BasePayload {
    VN_OBJECT_META_DECL;

    int derived = 0;
};

// 载荷的元数据写在一处：Type::obtain 遇到已注册的类型会返回旧的，重复定义不再是错误。
VN_OBJECT_META_IMPL(TestPayload, vn::Object)
VN_OBJECT_META_IMPL(OtherPayload, vn::Object)
VN_OBJECT_META_IMPL(BasePayload, vn::Object)
VN_OBJECT_META_IMPL(DerivedPayload, BasePayload)

/**
 * @brief 载荷的字段赋値式工厂：派生 Object 之后它不再是聚合体，指定初始化器（.value = …）不再可用。
 */
TestPayload makePayload(int value, vn::String locator = vn::String())
{
    TestPayload payload;
    payload.value   = value;
    payload.locator = std::move(locator);
    return payload;
}

/// 拷贝计数放在文件级可变变量上（不是载荷的成员）：挪动/返回载荷不会把计数挪走，只有真的拷一份才会加。
int s_payload_copies = 0;

/**
 * @brief 一个会计数的载荷：用来钉“**框架不替任何人拷贝载荷**”。
 */
struct CountedPayload : public vn::Object {
    VN_OBJECT_META_DECL;

    int value = 0;

    CountedPayload() = default;

    explicit CountedPayload(int v)
      : value(v)
    {}

    /**
     * @brief 只有拷贝构造计数：框架要是偷偷留了一份，就正好在这里露出来。
     */
    CountedPayload(const CountedPayload& other)
      : vn::Object(other)
      , value(other.value)
    {
        ++s_payload_copies;
    }
};

VN_OBJECT_META_IMPL(CountedPayload, vn::Object)

/**
 * @brief 一个注册项：id + 显示名 + 一个造 TestDocument 的工厂（dirty / 析构计数器可配）。
 */
vn::appfw::DocumentTypeRegistration testTypeRegistration(bool dirty, int* destroyed, const vn::String& type_id = kType)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = type_id;
    registration.display_name = u8"测试文档";
    const vn::String id       = type_id;
    registration.create       = [dirty, destroyed, id](const vn::appfw::CommandArguments&) {
        return std::make_unique<TestDocument>(id, dirty, destroyed);
    };
    return registration;
}

bool registerTestType(vn::appfw::DocumentManager& manager, bool dirty, int* destroyed)
{
    return manager.registerType(testTypeRegistration(dirty, destroyed));
}

/**
 * @brief 一个标题可设的文档：查找用例需要“同名 / 标题恰好是另一个类型 id”这类情形。
 */
class NamedDocument final : public vn::appfw::Document {
  public:
    NamedDocument(vn::String type_id, vn::String title)
      : type_id_(std::move(type_id))
      , title_(std::move(title))
    {}

    vn::String typeId() const override
    {
        return type_id_;
    }

    vn::String title() const override
    {
        return title_;
    }

    bool isDirty() const override
    {
        return false;
    }

  private:
    vn::String type_id_;
    vn::String title_;
};

/**
 * @brief 登记一个工厂只建 NamedDocument（标题固定）的类型。
 */
bool registerNamedType(vn::appfw::DocumentManager& manager, const vn::String& type_id, const vn::String& title)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = type_id;
    registration.create  = [type_id, title](const vn::appfw::CommandArguments&) {
        return std::make_unique<NamedDocument>(type_id, title);
    };
    return manager.registerType(registration);
}

} // namespace

TEST(DocumentTest, RegisteringATypeLetsTheManagerCreateIt)
{
    vn::appfw::DocumentManager manager;
    EXPECT_FALSE(manager.isTypeRegistered(kType));
    EXPECT_TRUE(manager.types().empty());

    ASSERT_TRUE(registerTestType(manager, false, nullptr));
    EXPECT_TRUE(manager.isTypeRegistered(kType));

    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    EXPECT_EQ(types[0].type_id, kType);
    EXPECT_EQ(types[0].display_name, u8"测试文档");

    int opened = 0;
    manager.opened.connect([&opened](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs&) { ++opened; }).detach();

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->typeId(), kType);
    EXPECT_EQ(opened, 1);
    EXPECT_EQ(manager.documents().size(), 1u) << "事件发在入集合之后，处理函数应该看得到它";
    EXPECT_EQ(manager.current(), nullptr) << "创建与选中是两件事：create() 不动 current";

    EXPECT_TRUE(manager.close(document).isClosed());
    EXPECT_TRUE(manager.documents().empty());
}

TEST(DocumentTest, AnUnknownTypeOrAMismatchedFactoryCreatesNothing)
{
    vn::appfw::DocumentManager manager;
    EXPECT_EQ(manager.create(u8"nope"), nullptr) << "没注册过的类型建不出来";
    EXPECT_TRUE(manager.documents().empty());

    // 工厂与注册不符：注册在 kType 名下，却返回一个报别的类型的文档 ⇒ 拒（否则注册表与文档各说一套）。
    vn::appfw::DocumentTypeRegistration mismatched;
    mismatched.type_id = kType;
    mismatched.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(u8"other", false, nullptr); };
    ASSERT_TRUE(manager.registerType(mismatched));
    const vn::appfw::CreationResult refused = manager.create(vn::appfw::DocumentCreation{ kType, {} });
    EXPECT_EQ(refused.document, nullptr);
    EXPECT_NE(refused.reason.find(vn::String(u8"produced a document of type 'other'")), vn::String::npos)
      << refused.reason.as_std_str();
    EXPECT_EQ(manager.create(kType), nullptr);
    EXPECT_TRUE(manager.documents().empty());
}

TEST(DocumentTest, ATypeIdCannotBeClaimedTwice)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(testTypeRegistration(false, nullptr)));

    vn::appfw::DocumentTypeRegistration second;
    second.type_id      = kType;
    second.display_name = u8"二";
    second.create       = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(kType, false, nullptr); };
    EXPECT_FALSE(manager.registerType(second));

    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    EXPECT_EQ(types[0].display_name, u8"测试文档") << "拒绝重名时不能把原来那一个换掉";

    vn::appfw::DocumentTypeRegistration unnamed;
    unnamed.create = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(kType, false, nullptr); };
    EXPECT_FALSE(manager.registerType(unnamed)) << "空 id 拒绝";
}

TEST(DocumentTest, TheCurrentDocumentMustBeOneTheManagerOwns)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));
    vn::appfw::Document* first  = manager.create(kType);
    vn::appfw::Document* second = manager.create(kType);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    int changes = 0;
    manager.current_changed.connect([&changes](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs&) { ++changes; }).detach();

    EXPECT_TRUE(manager.setCurrent(first));
    EXPECT_EQ(manager.current(), first);
    EXPECT_EQ(changes, 1);

    EXPECT_TRUE(manager.setCurrent(first)) << "选中的没变：算成功";
    EXPECT_EQ(changes, 1) << "值没变就不发事件";

    EXPECT_TRUE(manager.setCurrent(nullptr));
    EXPECT_EQ(manager.current(), nullptr);
    EXPECT_EQ(changes, 2) << "nullptr 表示“没有当前文档”，是一次真变化";

    // 不是本管理器的文档：拒绝，而且当前选择一动不动。
    TestDocument stranger(kType, false, nullptr);
    EXPECT_TRUE(manager.setCurrent(second));
    EXPECT_FALSE(manager.setCurrent(&stranger));
    EXPECT_EQ(manager.current(), second);
}

TEST(DocumentTest, TheOpenSetIsLookedUpByTitleOrTypeId)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerNamedType(manager, u8"cube", u8"立方体"));
    ASSERT_TRUE(registerNamedType(manager, u8"mesh", u8"网格"));
    ASSERT_TRUE(registerNamedType(manager, u8"alias", u8"mesh")); // 标题恰好是另一个类型的 id

    vn::appfw::Document* first  = manager.create(u8"cube");
    vn::appfw::Document* second = manager.create(u8"cube");
    vn::appfw::Document* grid   = manager.create(u8"mesh");
    vn::appfw::Document* titled = manager.create(u8"alias");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(grid, nullptr);
    ASSERT_NE(titled, nullptr);

    // 同名文档全部返回：歧义归调用者（切换命令会说清楚，选择器会列出来），这里不替它挑一份。
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"立方体"), (std::vector<vn::appfw::Document*>{ first, second }));

    // 标题压过类型 id：“mesh”既是那份文档的标题，又是另一个类型的 id。
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"mesh"), (std::vector<vn::appfw::Document*>{ titled }));

    // 没有同名文档时按类型 id 找，顺序 = 打开顺序。
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"cube"), (std::vector<vn::appfw::Document*>{ first, second }));

    // 空文本与没人用的名字都匹配不到东西。
    EXPECT_TRUE(manager.findByTitleOrTypeId(vn::String()).empty());
    EXPECT_TRUE(manager.findByTitleOrTypeId(u8"不存在").empty());

    // 关掉的那份不再出现。
    ASSERT_TRUE(manager.close(second).isClosed());
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"立方体"), (std::vector<vn::appfw::Document*>{ first }));
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"cube"), (std::vector<vn::appfw::Document*>{ first }));
    EXPECT_EQ(manager.findByTitleOrTypeId(u8"mesh"), (std::vector<vn::appfw::Document*>{ titled }));
    EXPECT_EQ(manager.documents(), (std::vector<vn::appfw::Document*>{ first, grid, titled })) << "查找不改变集合本身";
}

TEST(DocumentTest, ClosingADirtyDocumentIsRefusedAndChangesNothing)
{
    vn::appfw::DocumentManager manager;
    int                        destroyed = 0;
    ASSERT_TRUE(registerTestType(manager, true, &destroyed));

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager.setCurrent(document));

    int closed = 0;
    manager.closed.connect([&closed](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs&) { ++closed; }).detach();

    EXPECT_FALSE(manager.close(document).isClosed()) << "脏文档被 canClose() 拒";
    EXPECT_EQ(manager.documents().size(), 1u) << "被拒 ⇒ 集合不动";
    EXPECT_EQ(manager.current(), document) << "被拒 ⇒ 当前选择不动";
    EXPECT_EQ(closed, 0) << "被拒 ⇒ 不发 closed";
    EXPECT_EQ(destroyed, 0) << "被拒 ⇒ 对象也不该被销毁";

    // 存过之后就能关：宿主先 save()，再 close()。
    static_cast<TestDocument*>(document)->setDirty(false);
    EXPECT_TRUE(manager.close(document).isClosed());
}

TEST(DocumentTest, ATypeThatAllowsClosingWhileDirtyIsClosed)
{
    vn::appfw::DocumentManager          manager;
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kType;
    registration.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<AlwaysCloseableDocument>(kType, true, nullptr); };
    ASSERT_TRUE(manager.registerType(registration));

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(document->isDirty());
    EXPECT_TRUE(document->canClose()) << "这个类型覆写了 canClose()";
    EXPECT_TRUE(manager.close(document).isClosed()) << "覆写之后脏也能关（“要不要问用户”是宿主的事）";
    EXPECT_TRUE(manager.documents().empty());
}

TEST(DocumentTest, ClosingErasesTheDocumentFirstAndDestroysItAfterTheEvent)
{
    vn::appfw::DocumentManager manager;
    int                        destroyed = 0;
    ASSERT_TRUE(registerTestType(manager, false, &destroyed));
    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);

    std::size_t documents_seen = 99;
    vn::String  type_seen;
    bool        same_pointer = false;
    manager.closed
        .connect([&](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs& args) {
            documents_seen = owner.documents().size();
            same_pointer   = (args.document() == document);
            type_seen      = args.document()->typeId();
        })
        .detach();

    EXPECT_TRUE(manager.close(document).isClosed());
    EXPECT_EQ(documents_seen, 0u) << "先出集合，再发事件（处理函数看到的是当下的集合）";
    EXPECT_TRUE(same_pointer);
    EXPECT_EQ(type_seen, kType) << "事件期间对象还活着，能读";
    EXPECT_EQ(destroyed, 1) << "close() 返回时已经销毁（没有别的拥有者）";
}

TEST(DocumentTest, ClosingTheCurrentDocumentClearsItBeforeFiringClosed)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));
    vn::appfw::Document* first  = manager.create(kType);
    vn::appfw::Document* second = manager.create(kType);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(manager.setCurrent(first));

    std::vector<vn::String> order;
    manager.current_changed
        .connect([&order](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs& args) {
            order.push_back(args.document() == nullptr ? u8"cleared" : u8"current");
        })
        .detach();
    manager.closed
        .connect([&](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs&) {
            order.push_back(u8"closed");
            // 宿主在这里挑下一个：这一次选择不能被随后那次通知覆盖。
            EXPECT_TRUE(owner.setCurrent(second));
        })
        .detach();

    EXPECT_TRUE(manager.close(first).isClosed());

    // 三次通知，次序就是契约：先"当前文档没有了"，再 closed，最后是宿主在 closed 里挑的那一个被宣告。
    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(order[0], u8"cleared") << "current_changed(null) 先于 closed";
    EXPECT_EQ(order[1], u8"closed");
    EXPECT_EQ(order[2], u8"current") << "closed 里挑的下一个被宣告，而不是被随后一次通知覆盖";
    EXPECT_EQ(manager.current(), second);
}

TEST(DocumentTest, ClosingSomethingTheManagerDoesNotOwnIsRefused)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    TestDocument stranger(kType, false, nullptr);
    EXPECT_FALSE(manager.close(&stranger).isClosed());
    EXPECT_FALSE(manager.close(nullptr).isClosed());
}

TEST(DocumentTest, RegisteringATypeRecordsWhatAManagerPanelNeeds)
{
    vn::appfw::DocumentManager manager;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = kType;
    registration.display_name = u8"测试文档";
    registration.description  = u8"给面板看的一行";
    registration.icon         = u8"<svg/>";
    registration.create       = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(kType, false, nullptr); };
    ASSERT_TRUE(manager.registerType(registration));

    // Opener registrations are listed apart from the type's own facts: what it can be built from is the registry's
    // fact, not a projection on DocumentTypeInfo.
    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id  = kType,
      .priority = 3,
      .open     = [](const TestPayload&) -> std::unique_ptr<vn::appfw::Document> { return nullptr; },
    }));
    ASSERT_TRUE(manager.registerOpener<OtherPayload>({
      .type_id  = kType,
      .priority = 1,
      .open     = [](const OtherPayload&) -> std::unique_ptr<vn::appfw::Document> { return nullptr; },
    }));

    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    EXPECT_EQ(types[0].type_id, kType);
    EXPECT_EQ(types[0].display_name, u8"测试文档");
    EXPECT_EQ(types[0].description, u8"给面板看的一行");
    EXPECT_EQ(types[0].icon, u8"<svg/>");
    EXPECT_TRUE(types[0].can_create);
    EXPECT_TRUE(types[0].owner.empty()) << "独立管理器没有 Application，owner 只能是空";

    EXPECT_FALSE(types[0].can_open) << "没有可读格式就没有打开入口，要如实说";
    EXPECT_FALSE(types[0].can_save);

    const std::vector<vn::appfw::DocumentOpenerInfo> openers = manager.openers();
    ASSERT_EQ(openers.size(), 2u);
    EXPECT_EQ(openers[0].type_id, kType);
    EXPECT_EQ(openers[0].payload_type, TestPayload::desc()->fullName()) << "载荷名来自载荷自己的元数据，不是登记时另给的名字（两者不会各说一套）";
    EXPECT_NE(openers[0].payload_type.find(u8"TestPayload"), vn::String::npos);
    EXPECT_EQ(openers[0].priority, 3);
    EXPECT_EQ(openers[1].payload_type, OtherPayload::desc()->fullName()) << "按登记顺序列出";
    EXPECT_EQ(openers[1].priority, 1);
}

TEST(DocumentTest, ATypeWithoutACreateFactoryCanOnlyBeOpened)
{
    vn::appfw::DocumentManager manager;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = kType;
    registration.display_name = u8"只能打开的类型";
    // create 留空是**合法**的：没有"空实例"可起步的类型（只能从某个来源读出来）就是这样。
    ASSERT_TRUE(manager.registerType(registration));

    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    EXPECT_FALSE(types[0].can_create);
    EXPECT_EQ(manager.create(kType), nullptr) << "没有 create 工厂就建不出来";
    EXPECT_TRUE(manager.documents().empty());

    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id = kType,
      .open    = [](const TestPayload&) -> std::unique_ptr<vn::appfw::Document> { return std::make_unique<TestDocument>(kType, false, nullptr); },
    }));
    TestPayload payload = makePayload(0);
    EXPECT_NE(manager.open(&payload), nullptr) << "但打开这条路是通的";
}

TEST(DocumentTest, AnOpenerBuildsADocumentFromAPayloadAndDecidesItsSource)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id = kType,
      .open    = [](const TestPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          auto document = std::make_unique<TestDocument>(kType, false, nullptr);
          // 来源由**打开器**给出：只有它知道调用方带来的 locator 是什么（框架从不解释它）。
          document->adoptSource(vn::appfw::DocumentSource{ u8"file", payload.locator });
          return document;
      },
    }));

    int opened = 0;
    manager.opened.connect([&opened](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs&) { ++opened; }).detach();

    TestPayload          opening_payload = makePayload(7, u8"/tmp/cell.vcell");
    vn::appfw::Document* document        = manager.open(&opening_payload);
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->typeId(), kType);
    EXPECT_TRUE(document->source().valid());
    EXPECT_EQ(document->source().scheme, u8"file");
    EXPECT_EQ(document->source().address, u8"/tmp/cell.vcell");

    // 「自己拷」那一半：载荷事后被改掉，文档手里还是它自己拷下来的那份（不是指向载荷的指针）。
    opening_payload.locator = u8"/tmp/other.vcell";
    EXPECT_EQ(document->source().address, u8"/tmp/cell.vcell") << "文档持有自己拷下来的地址，不是载荷的指针";

    EXPECT_EQ(manager.documents().size(), 1u) << "事件发在入集合之后";
    EXPECT_EQ(opened, 1);
}

TEST(DocumentTest, ADocumentWithoutAFormatCannotBeSaved)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    // Neither a format nor a source: the manager has nothing to write with or to.
    vn::appfw::Document* plain = manager.create(kType);
    ASSERT_NE(plain, nullptr);
    EXPECT_FALSE(plain->source().valid()) << "新建的文档没有来源";
    EXPECT_TRUE(plain->format().empty()) << "a created document has no format";
    EXPECT_FALSE(manager.canSave(*plain));
    EXPECT_FALSE(manager.save(*plain));

    // A source alone is not enough: without a recorded writable format the manager still cannot save.
    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id = kType,
      .open    = [](const TestPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          auto document = std::make_unique<TestDocument>(kType, false, nullptr);
          document->adoptSource(vn::appfw::DocumentSource{ u8"file", payload.locator });
          return document;
      },
    }));
    TestPayload          no_format_payload = makePayload(0, u8"/tmp/cell.vcell");
    vn::appfw::Document* sourced           = manager.open(&no_format_payload);
    ASSERT_NE(sourced, nullptr);
    EXPECT_TRUE(sourced->source().valid());
    EXPECT_FALSE(manager.canSave(*sourced)) << "没有可写格式的文档存不了";
    EXPECT_FALSE(manager.save(*sourced));
}

namespace
{

/**
 * @brief Registers a created type with a content callback and one writable format whose writes are counted.
 *
 * @param manager  Manager to install into.
 * @param writes   Receives the successful writes.
 */
void installWritableType(vn::appfw::DocumentManager& manager, int& writes)
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kType;
    registration.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(kType, false, nullptr); };
    registration.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<TestPayload>(); // the writer ignores the payload's fields; it only counts
    };
    ASSERT_TRUE(manager.registerType(registration));

    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = kType;
    format.name       = u8"vdevpkg";
    format.extensions = { vn::String(u8"vdevpkg") };
    format.write      = [&writes](const vn::Object&, const vn::appfw::DocumentSource&) {
        ++writes;
        return true;
    };
    ASSERT_TRUE(manager.registerFormat(format));
}

} // namespace

TEST(DocumentTest, ASaveAsRecordsTheNewSourceAndThenSaveWritesThere)
{
    vn::appfw::DocumentManager manager;
    int                         writes = 0;
    installWritableType(manager, writes);

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    EXPECT_FALSE(manager.canSave(*document)) << "a created document has neither a format nor a source";

    const vn::appfw::DocumentSource file{ u8"file", u8"/tmp/robot.vdevpkg" };
    EXPECT_TRUE(manager.saveAs(*document, file, u8"vdevpkg"));
    EXPECT_TRUE(document->source() == file) << "写成功才记下新来源";
    EXPECT_EQ(document->format(), vn::String(u8"vdevpkg")) << "写成功才记下格式";
    EXPECT_EQ(writes, 1);

    EXPECT_TRUE(manager.canSave(*document));
    EXPECT_TRUE(manager.save(*document)) << "save() 写回 saveAs() 记下的来源";
    EXPECT_EQ(writes, 2);
    EXPECT_TRUE(document->source() == file);
}

// 成功的 save-as 公布已确立的 source + format；原地 save 不改变 origin 不广播，失败不改任何东西也不广播。
TEST(DocumentTest, ASuccessfulSaveAsAnnouncesItsEstablishedOrigin)
{
    vn::appfw::DocumentManager manager;
    int                         writes = 0;
    installWritableType(manager, writes);

    int                          announcements = 0;
    vn::appfw::DocumentSource    seen_source;
    vn::String                   seen_format;
    manager.saved_as
      .connect([&](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs& args) {
          ++announcements;
          seen_source = args.document()->source();
          seen_format = args.document()->format();
      })
      .detach();

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(announcements, 0);

    const vn::appfw::DocumentSource file{ u8"file", u8"/tmp/announced.vdevpkg" };
    ASSERT_TRUE(manager.saveAs(*document, file, u8"vdevpkg"));
    EXPECT_EQ(announcements, 1);
    EXPECT_TRUE(seen_source == file);
    EXPECT_EQ(seen_format, vn::String(u8"vdevpkg"));

    ASSERT_TRUE(manager.save(*document)) << "原地保存不改 origin，不广播 saved_as";
    EXPECT_EQ(announcements, 1);

    EXPECT_FALSE(manager.saveAs(*document, {}, u8"vdevpkg")) << "无效来源拒绝";
    EXPECT_FALSE(manager.saveAs(*document, file, u8"absent")) << "未知格式拒绝";
    EXPECT_EQ(announcements, 1) << "失败的 save-as 不广播";
}

TEST(DocumentTest, AFailedSaveAsKeepsTheSourceItAlreadyHad)
{
    vn::appfw::DocumentManager manager;
    int                         writes = 0;
    bool                        refuse = false;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kType;
    registration.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<TestDocument>(kType, false, nullptr); };
    registration.content = [](const vn::appfw::Document&) -> std::unique_ptr<vn::Object> {
        return std::make_unique<TestPayload>();
    };
    ASSERT_TRUE(manager.registerType(registration));
    vn::appfw::DocumentFormatRegistration format;
    format.type_id    = kType;
    format.name       = u8"vdevpkg";
    format.extensions = { vn::String(u8"vdevpkg") };
    format.write      = [&writes, &refuse](const vn::Object&, const vn::appfw::DocumentSource&) {
        if (refuse) {
            return false;
        }
        ++writes;
        return true;
    };
    ASSERT_TRUE(manager.registerFormat(format));

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    const vn::appfw::DocumentSource old_source{ u8"file", u8"/tmp/old.vdevpkg" };
    ASSERT_TRUE(manager.saveAs(*document, old_source, u8"vdevpkg"));
    EXPECT_EQ(writes, 1);

    refuse = true;
    EXPECT_FALSE(manager.saveAs(*document, { u8"file", u8"/tmp/new.vdevpkg" }, u8"vdevpkg"));
    EXPECT_TRUE(document->source() == old_source) << "写失败不换来源，用户才能把同一个问题再答一次";
    EXPECT_EQ(document->format(), vn::String(u8"vdevpkg"));
    EXPECT_EQ(writes, 1);
    EXPECT_FALSE(manager.saveAs(*document, {}, u8"vdevpkg")) << "无效来源不写任何地方";
}

TEST(DocumentTest, ATypeWithNoSaveFormatOffersNothingToSaveAs)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));
    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);

    const std::optional<vn::appfw::DocumentTypeInfo> info = manager.typeInfo(kType);
    ASSERT_TRUE(info.has_value());
    EXPECT_FALSE(info->can_save);
    EXPECT_TRUE(info->save_extensions.empty()) << "哪里都不写的类型：没有可提供的保存格式";
    EXPECT_FALSE(manager.canSave(*document));
    EXPECT_FALSE(manager.saveAs(*document, { u8"file", u8"/tmp/robot.vdevpkg" }, u8"vdevpkg"));
}

TEST(DocumentTest, AFileSourceRoundTripsThePathsUtf8Text)
{
    const std::filesystem::path     path(u8"/tmp/机器人.vdevpkg");
    const vn::appfw::DocumentSource source = vn::appfw::fileSource(path);

    EXPECT_TRUE(source.scheme == vn::String(u8"file"));
    EXPECT_TRUE(source.address == vn::String(path.u8string()));
    EXPECT_TRUE(vn::appfw::fileSourcePath(source) == path) << "非 ASCII 文件名往返一次仍是同一个路径";
    EXPECT_TRUE(vn::appfw::isFileSource(source)) << "a file source is recognised by the one file-scheme test";
    EXPECT_FALSE(vn::appfw::isFileSource({})) << "an empty source is no file source";
    EXPECT_FALSE(vn::appfw::isFileSource({ u8"ftp", u8"server/file" })) << "another scheme is no file source";
}

TEST(DocumentTest, ASaveSuggestsTheTitleUnderThePreferredSuffix)
{
    const std::vector<vn::String> extensions{ vn::String(u8"rsdev"), vn::String(u8"vdevpkg") };

    // The suffix is REPLACED, not appended: an opened document is titled after its file, so a title that already names
    // a format must not gain a second one.
    EXPECT_EQ(vn::appfw::suggestedFileName(vn::String(u8"robot"), extensions).u8string(), std::u8string(u8"robot.rsdev"));
    EXPECT_EQ(vn::appfw::suggestedFileName(vn::String(u8"robot.vdev"), extensions).u8string(), std::u8string(u8"robot.rsdev"));

    // Nothing to build a suggestion from answers nothing, so a picker starts empty instead of being handed a guess.
    EXPECT_TRUE(vn::appfw::suggestedFileName({}, extensions).empty());
    EXPECT_TRUE(vn::appfw::suggestedFileName(vn::String(u8"robot"), {}).empty());
}

TEST(DocumentTest, AnOpenerForAnUnregisteredTypeIsRefused)
{
    vn::appfw::DocumentManager manager;
    EXPECT_FALSE(manager.registerOpener<TestPayload>({
      .type_id = kType,
      .open    = [](const TestPayload&) -> std::unique_ptr<vn::appfw::Document> { return nullptr; },
    })) << "载荷没人能造出来，比不登记更糟：看起来能用，直到真去开一个";
    EXPECT_TRUE(manager.types().empty());
}

TEST(DocumentTest, NothingAcceptsAnUnknownPayload)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));
    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id = kType,
      .open    = [](const TestPayload&) -> std::unique_ptr<vn::appfw::Document> { return std::make_unique<TestDocument>(kType, false, nullptr); },
    }));

    OtherPayload other;
    EXPECT_EQ(manager.open(&other), nullptr) << "没人登记过这种载荷";
    EXPECT_TRUE(manager.documents().empty());

    TestPayload known = makePayload(0);
    EXPECT_NE(manager.open(&known), nullptr);
    EXPECT_EQ(manager.documents().size(), 1u);
}

TEST(DocumentTest, TheFirstAcceptingOpenerWinsByScoreThenPriorityThenOrder)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    std::vector<std::string> tried;
    const auto open = [](const TestPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
        return payload.value > 10 ? std::make_unique<TestDocument>(kType, false, nullptr) : nullptr;
    };

    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id  = kType,
      .priority = 1,
      .open =
          [&tried, open](const TestPayload& payload) {
              tried.push_back("low");
              return open(payload);
          },
    }));
    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id  = kType,
      .priority = 5,
      .open =
          [&tried, open](const TestPayload& payload) {
              tried.push_back("high");
              return open(payload);
          },
    }));
    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id  = kType,
      .priority = 9,
      .open =
          [&tried, open](const TestPayload& payload) {
              tried.push_back("refined");
              return open(payload);
          },
      .refine = [](const TestPayload& payload) { return payload.value > 10 ? 0 : 99; },
    }));

    // value = 1：会细判那个给 99 ⇒ 先试；它拒（返回 nullptr）⇒ 再按 priority 试高优先、再低优先 ⇒ 都拒 ⇒ nullptr。
    // 顺序本身就是契约：score > priority > 登记顺序。
    TestPayload low_value = makePayload(1);
    EXPECT_EQ(manager.open(&low_value), nullptr);
    EXPECT_EQ(tried, (std::vector<std::string>{ "refined", "high", "low" }));

    // value = 20：会细判那个说"我不接"（score 0）⇒ 只剩高优先先试，成功就不再往下试。
    tried.clear();
    TestPayload high_value = makePayload(20);
    EXPECT_NE(manager.open(&high_value), nullptr);
    EXPECT_EQ(tried, (std::vector<std::string>{ "high" }));
}

// 登记里没有 open 回调：什么也造不出来 ⇒ 拒。这条检查必须在包装**之前**做 —— 包装过的 lambda 永远不是空的，
// 交给 addOpener() 去看 NULL 就永远看不见了。
TEST(DocumentTest, ARegistrationWithoutAnOpenCallbackIsRefused)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    EXPECT_FALSE(manager.registerOpener<TestPayload>({ .type_id = kType })) << "没有 open 就没有“能造出什么”";
    EXPECT_TRUE(manager.openers().empty()) << "被拒的登记不该出现在打开器表里";
}

TEST(DocumentTest, ANewDocumentHasNoSourceAndSourcesCompareByValue)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);
    EXPECT_FALSE(document->source().valid()) << "新建的文档没有来源（不是来源为空字符串那种意思）";

    const vn::appfw::DocumentSource none;
    const vn::appfw::DocumentSource file{ u8"file", u8"/tmp/a.vcell" };
    EXPECT_FALSE(none.valid());
    EXPECT_TRUE(file.valid());
    EXPECT_TRUE(file == (vn::appfw::DocumentSource{ u8"file", u8"/tmp/a.vcell" }));
    EXPECT_FALSE(file == (vn::appfw::DocumentSource{ u8"file", u8"/tmp/b.vcell" }));
    EXPECT_FALSE(file == (vn::appfw::DocumentSource{ u8"package", u8"/tmp/a.vcell" }));
    EXPECT_FALSE(file == none) << "宿主靠这个判断“同一个来源开了两个文档吗”";
    EXPECT_FALSE((vn::appfw::DocumentSource{ u8"file", u8"" }).valid()) << "空地址没有指名任何位置";
    EXPECT_FALSE((vn::appfw::DocumentSource{ u8"a:b", u8"/tmp/a.vcell" }).valid()) << "scheme 不能带冒号";
}

TEST(DocumentTest, ASourceHasOneCanonicalTextSpelling)
{
    const vn::appfw::DocumentSource file = vn::appfw::fileSource(std::filesystem::path(u8"C:\\dir\\a.stl"));
    EXPECT_TRUE(file.valid());
    EXPECT_EQ(vn::appfw::sourceText(file), vn::String(u8"file:C:\\dir\\a.stl"));

    // The address keeps every later colon (the drive letter is the first one).
    const std::optional<vn::appfw::DocumentSource> parsed = vn::appfw::sourceFromText(u8"file:C:\\dir\\a:b.stl");
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->scheme, vn::String(u8"file"));
    EXPECT_EQ(parsed->address, vn::String(u8"C:\\dir\\a:b.stl"));
    EXPECT_EQ(vn::appfw::sourceText(*parsed), vn::String(u8"file:C:\\dir\\a:b.stl"));

    // A non-file scheme round-trips too.
    const std::optional<vn::appfw::DocumentSource> remote = vn::appfw::sourceFromText(u8"ftp:server/cube.stl");
    ASSERT_TRUE(remote.has_value());
    EXPECT_EQ(remote->scheme, vn::String(u8"ftp"));
    EXPECT_EQ(remote->address, vn::String(u8"server/cube.stl"));
    EXPECT_EQ(vn::appfw::sourceText(*remote), vn::String(u8"ftp:server/cube.stl"));

    // No text, no source; an invalid source has no canonical text.
    EXPECT_FALSE(vn::appfw::sourceFromText(u8"").has_value());
    EXPECT_FALSE(vn::appfw::sourceFromText(u8"/tmp/a.stl").has_value()) << "no colon: no scheme";
    EXPECT_FALSE(vn::appfw::sourceFromText(u8":address").has_value()) << "empty scheme";
    EXPECT_FALSE(vn::appfw::sourceFromText(u8"file:").has_value()) << "empty address";
    EXPECT_TRUE(vn::appfw::sourceText(vn::appfw::DocumentSource{}).empty());
    EXPECT_TRUE(vn::appfw::sourceText(vn::appfw::DocumentSource{ u8"file", u8"" }).empty());
    EXPECT_TRUE(vn::appfw::sourceText(vn::appfw::DocumentSource{ u8"a:b", u8"/tmp/a.stl" }).empty());

    // A Windows path is not a source: it parses as scheme "C" (the drive separator is the first colon).
    const std::optional<vn::appfw::DocumentSource> windows_path = vn::appfw::sourceFromText(u8"C:\\dir\\a.stl");
    ASSERT_TRUE(windows_path.has_value());
    EXPECT_EQ(windows_path->scheme, vn::String(u8"C"));
    EXPECT_EQ(windows_path->address, vn::String(u8"\\dir\\a.stl"));
}

// 处理函数在 opened 里就把文档关了（“打开之后发现不对”）：契约是“要么给一个能用的文档，要么给空”，
// 绝不能把已经销毁的对象交回去。
TEST(DocumentTest, ADocumentClosedByItsOpenedHandlerIsNotHandedBack)
{
    vn::appfw::DocumentManager manager;
    int                        destroyed = 0;
    ASSERT_TRUE(registerTestType(manager, false, &destroyed));

    manager.opened.connect([&destroyed](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs& args) { EXPECT_TRUE(owner.close(args.document()).isClosed()); })
        .detach();

    EXPECT_EQ(manager.create(kType), nullptr) << "文档在 opened 里被关掉 ⇒ 不能把已销毁的对象交回去";
    EXPECT_TRUE(manager.documents().empty());
    EXPECT_EQ(destroyed, 1);
}

// 一个处理器在 opened 里关掉文档：同一事件剩下的处理器仍拿到活着的文档（读到标题），销毁延到整次派发结束。
TEST(DocumentTest, ADocumentClosedDuringOpenedStaysAliveForTheRestOfTheDispatch)
{
    vn::appfw::DocumentManager manager;
    int                        destroyed = 0;
    ASSERT_TRUE(registerTestType(manager, false, &destroyed));

    bool closed             = false;
    int  destroyed_at_close = -1;
    manager.opened
      .connect([&](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs& args) {
          closed             = owner.close(args.document()).isClosed();
          destroyed_at_close = destroyed;
      })
      .detach();

    bool        second_seen     = false;
    int         destroyed_at_read = -1;
    vn::String  seen_title;
    manager.opened
      .connect([&](vn::appfw::DocumentManager&, vn::appfw::DocumentEventArgs& args) {
          second_seen      = true;
          seen_title       = args.document() != nullptr ? args.document()->title() : vn::String{};
          destroyed_at_read = destroyed;
      })
      .detach();

    EXPECT_EQ(manager.create(kType), nullptr) << "被关掉的文档不会当作结果交回来";
    EXPECT_TRUE(closed);
    EXPECT_EQ(destroyed_at_close, 0) << "close() 在派发中只退集合并延后销毁";
    EXPECT_TRUE(second_seen);
    EXPECT_EQ(seen_title, vn::String(u8"测试文档"));
    EXPECT_EQ(destroyed_at_read, 0) << "剩余处理器读文档时对象仍然活着";
    EXPECT_EQ(destroyed, 1) << "最外层事件派发结束后才销毁";
}

// current_changed 处理器关掉刚选中的文档：setCurrent 不能谎报成功，文档同样在派发结束后才销毁。
TEST(DocumentTest, ACurrentChangedHandlerClosingTheSelectedDocumentIsReported)
{
    vn::appfw::DocumentManager manager;
    int                        destroyed = 0;
    ASSERT_TRUE(registerTestType(manager, false, &destroyed));
    vn::appfw::Document* document = manager.create(kType);
    ASSERT_NE(document, nullptr);

    bool closed = false;
    manager.current_changed
      .connect([&](vn::appfw::DocumentManager& owner, vn::appfw::DocumentEventArgs& args) {
          if (args.document() != nullptr) {
              closed = owner.close(args.document()).isClosed();
          }
      })
      .detach();

    EXPECT_FALSE(manager.setCurrent(document)) << "处理器关闭了选中的文档：current() 不再是它";
    EXPECT_TRUE(closed);
    EXPECT_EQ(manager.current(), nullptr);
    EXPECT_EQ(destroyed, 1);
}

// 匹配期间打开器表被撑大（某个 refine 里登记了新打开器）：正在被调用的那个 std::function 必须还活着，
// 而且这一次 open 只考虑它开始时就已经登记好的打开器（同 EventBus::publish 的计划快照）。
TEST(DocumentTest, AnOpenerRegisteredWhileMatchingDoesNotJoinThatCall)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    int        registered_late = 0;
    const auto open_document   = [](const TestPayload&) -> std::unique_ptr<vn::appfw::Document> { return std::make_unique<TestDocument>(kType, false, nullptr); };

    ASSERT_TRUE(manager.registerOpener<TestPayload>({
      .type_id  = kType,
      .priority = 1,
      .open     = open_document,
      .refine =
          [&](const TestPayload&) {
              // 这个 refine 还在跑的时候就把表撑大：扩容会搬走正在执行的那个 std::function。
              if (registered_late == 0) {
                  ++registered_late;
                  EXPECT_TRUE(manager.registerOpener<TestPayload>({ .type_id = kType, .priority = 5, .open = open_document }));
              }
              return 0; // 我不接这个载荷
          },
    }));

    // 第一个拒了，而刚登记的那个不参与这一次 ⇒ 这一次没有任何打开器。
    TestPayload opening = makePayload(1);
    EXPECT_EQ(manager.open(&opening), nullptr) << "匹配期间登记的打开器不参与这一次";

    // 登记是活的：下一次就轮到它了。
    EXPECT_NE(manager.open(&opening), nullptr) << "下一次 open 就该看得到它";
    EXPECT_EQ(registered_late, 1);
}

// 注册基类 = 接受派生：打开器拿到的是它登记的那个类型，但对象其实就是派生那个（不是切片出来的副本）。
TEST(DocumentTest, AnOpenerRegisteredForABasePayloadReceivesADerivedOne)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    int  seen_base     = -1;
    bool still_derived = false;
    ASSERT_TRUE(manager.registerOpener<BasePayload>({
      .type_id = kType,
      .open    = [&](const BasePayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          seen_base     = payload.base;
          still_derived = obj_cast<DerivedPayload>(&payload) != nullptr;
          return std::make_unique<TestDocument>(kType, false, nullptr);
      },
    }));

    DerivedPayload derived;
    derived.base    = 3;
    derived.derived = 4;
    EXPECT_NE(manager.open(&derived), nullptr) << "注册基类就该接住派生载荷"
                                               << "（否则 wrapper 里的 obj_cast 能过、匹配却先把人挡了）";
    EXPECT_EQ(seen_base, 3);
    EXPECT_TRUE(still_derived) << "进来的是同一个对象，只是以基类引用看它（没有切片拷贝）";
}

// 多个登记都能接：**更具体的先试**（类型说的是“这类载荷归我”），分数/优先级只在同层之间排序；
// 具体的拒了/返回空，才回落到基类那个——这就是“基类登记当兜底”的用法。
TEST(DocumentTest, TheMostSpecificPayloadTypeIsTriedFirst)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    std::vector<std::string> tried;
    // 基类：分数与优先级都更高（99 / +9），但它在谱系上更远，所以必须后试。
    ASSERT_TRUE(manager.registerOpener<BasePayload>({
      .type_id  = kType,
      .priority = 9,
      .open     = [&tried](const BasePayload&) -> std::unique_ptr<vn::appfw::Document> {
          tried.push_back("base");
          return std::make_unique<TestDocument>(kType, false, nullptr);
      },
      .refine = [](const BasePayload&) { return 99; },
    }));
    // 派生：优先级是负的，而且遇上 derived == 0 就拒（"这个具体种类我不接"）。
    ASSERT_TRUE(manager.registerOpener<DerivedPayload>({
      .type_id  = kType,
      .priority = -5,
      .open     = [&tried](const DerivedPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          tried.push_back("derived");
          return payload.derived == 0 ? nullptr : std::make_unique<TestDocument>(kType, false, nullptr);
      },
    }));

    DerivedPayload specific;
    specific.derived = 1;
    EXPECT_NE(manager.open(&specific), nullptr);
    EXPECT_EQ(tried, (std::vector<std::string>{ "derived" })) << "具体者先试，成功就不再往下试（分数 99 也抢不走）";

    tried.clear();
    DerivedPayload refused;
    EXPECT_NE(manager.open(&refused), nullptr) << "具体的拒了 ⇒ 回落到基类那个（兜底）";
    EXPECT_EQ(tried, (std::vector<std::string>{ "derived", "base" }));
}

// 框架**不处理拷贝逻辑**：“自己拷”归派生类型（把需要的字段拷进文档），“提前拷”归业务（调用方在调 open 之前把要
// 留住的东西留住）。这条钉住框架那一半：从调用方手里到打开器拿到的 `const Payload&`，**一次载荷拷贝都不该发生**。
TEST(DocumentTest, TheFrameworkDoesNotCopyAPayload)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(registerTestType(manager, false, nullptr));

    int value_seen = -1;
    ASSERT_TRUE(manager.registerOpener<CountedPayload>({
      .type_id = kType,
      .open    = [&value_seen](const CountedPayload& payload) -> std::unique_ptr<vn::appfw::Document> {
          value_seen = payload.value;
          return std::make_unique<TestDocument>(kType, false, nullptr);
      },
    }));

    CountedPayload counted(5);
    s_payload_copies = 0; // 从这一刻开始数：只数 open() 这一路上有没有人拷贝它
    ASSERT_NE(manager.open(&counted), nullptr);
    EXPECT_EQ(s_payload_copies, 0) << "框架不拷载荷（要留就由类型或调用方自己拷）";
    EXPECT_EQ(value_seen, 5) << "打开器看到的是同一个对象";
}

// ⑥ 创建的选择：类型可以声明"新建一个我，能告诉我什么"，create() 用同一套命令参数词汇校验这些值，
//    工厂只会在合规的值下被调用。—— 一个动作一个说法，不是每个入口自己再写一遍"什么算合法"。
TEST(DocumentTest, ATypeDeclaresWhatANewOneMayBeTold)
{
    vn::appfw::DocumentManager manager;

    vn::String seen_kind;
    vn::String seen_name;
    int        made = 0;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kType;
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name          = u8"kind",
      .kind          = vn::appfw::CommandParameterKind::Choice,
      .default_value = vn::appfw::CommandValue(u8"round"),
      .description   = u8"shape",
      .choices       = { u8"round", u8"square" },
    });
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name        = u8"name",
      .kind        = vn::appfw::CommandParameterKind::String,
      .required    = true,
      .description = u8"the document's name",
    });
    registration.create = [&seen_kind, &seen_name, &made](const vn::appfw::CommandArguments& values) -> std::unique_ptr<vn::appfw::Document> {
        ++made;
        seen_kind = values.value<vn::String>(u8"kind").value_or(vn::String());
        seen_name = values.value<vn::String>(u8"name").value_or(vn::String());
        return std::make_unique<TestDocument>(kType, false, nullptr);
    };
    ASSERT_TRUE(manager.registerType(registration));

    // 声明本身是可读的：列出类型的地方（New 界面、脚本帮助）不必再猜一遍。
    const std::vector<vn::appfw::DocumentTypeInfo> types = manager.types();
    ASSERT_EQ(types.size(), 1u);
    ASSERT_EQ(types[0].creation.parameters.size(), 2u);
    EXPECT_EQ(types[0].creation.parameters[0].name, vn::String(u8"kind"));
    EXPECT_EQ(types[0].creation.parameters[0].choices.size(), 2u);

    // 说出来的值生效，没说的用默认值：工厂看到的是规范形式。
    const vn::appfw::CreationResult created = manager.create(vn::appfw::DocumentCreation{
      kType,
      vn::appfw::CommandArguments::fromValues({ { vn::String(u8"name"), vn::appfw::CommandValue(u8"crate") } }) });
    ASSERT_NE(created.document, nullptr) << created.reason.as_std_str();
    EXPECT_TRUE(created.reason.empty());
    EXPECT_EQ(seen_kind, vn::String(u8"round"));
    EXPECT_EQ(seen_name, vn::String(u8"crate"));
    EXPECT_EQ(made, 1);
    EXPECT_EQ(manager.current(), nullptr) << "创建与选中仍是两件事";
}

TEST(DocumentTest, CreationValuesThatDoNotFitAreRefusedWithASentence)
{
    vn::appfw::DocumentManager manager;

    int made = 0;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = kType;
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name          = u8"kind",
      .kind          = vn::appfw::CommandParameterKind::Choice,
      .default_value = vn::appfw::CommandValue(u8"round"),
      .description   = u8"shape",
      .choices       = { u8"round", u8"square" },
    });
    registration.create = [&made](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        ++made;
        return std::make_unique<TestDocument>(kType, false, nullptr);
    };
    ASSERT_TRUE(manager.registerType(registration));

    // 未声明的名字：说的比类型知道的更多。
    const vn::appfw::CreationResult unknown = manager.create(vn::appfw::DocumentCreation{
      kType, vn::appfw::CommandArguments::fromValues({ { vn::String(u8"colour"), vn::appfw::CommandValue(u8"red") } }) });
    EXPECT_EQ(unknown.document, nullptr);
    EXPECT_NE(unknown.reason.find(vn::String(u8"unknown parameter --colour")), vn::String::npos)
      << unknown.reason.as_std_str();

    // 不是声明的选择之一。
    const vn::appfw::CreationResult bad_choice = manager.create(vn::appfw::DocumentCreation{
      kType, vn::appfw::CommandArguments::fromValues({ { vn::String(u8"kind"), vn::appfw::CommandValue(u8"triangle") } }) });
    EXPECT_EQ(bad_choice.document, nullptr);
    EXPECT_NE(bad_choice.reason.find(vn::String(u8"expects one of round, square")), vn::String::npos)
      << bad_choice.reason.as_std_str();

    // 必填缺席：默认值不替调用方猜。
    vn::appfw::DocumentTypeRegistration with_required;
    with_required.type_id = u8"needs_a_name";
    with_required.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name        = u8"name",
      .kind        = vn::appfw::CommandParameterKind::String,
      .required    = true,
      .description = u8"the document's name",
    });
    with_required.create = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        return std::make_unique<TestDocument>(u8"needs_a_name", false, nullptr);
    };
    ASSERT_TRUE(manager.registerType(with_required));

    const vn::appfw::CreationResult missing = manager.create(vn::appfw::DocumentCreation{ u8"needs_a_name", {} });
    EXPECT_EQ(missing.document, nullptr);
    EXPECT_NE(missing.reason.find(vn::String(u8"missing required parameter --name")), vn::String::npos)
      << missing.reason.as_std_str();

    // 没有任何一次拒绝调用过工厂。
    EXPECT_EQ(made, 0);
    EXPECT_TRUE(manager.documents().empty());
}

// A creation set is checked by the same funnel a command's arguments go through, so a declared constraint applies to a
// document's creation values exactly as it applies to a call.
TEST(DocumentTest, CreationValuesObeyTheDeclaredConstraint)
{
    vn::appfw::DocumentManager manager;

    int made = 0;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = u8"constrained_creation";
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name       = u8"count",
      .kind       = vn::appfw::CommandParameterKind::Integer,
      .required   = true,
      .constraint = vn::appfw::CommandNumberInterval{ .lower = vn::appfw::CommandNumberBound{ 1.0, false },
                                               .upper = vn::appfw::CommandNumberBound{ 4.0, false } },
    });
    registration.create = [&made](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        ++made;
        return std::make_unique<TestDocument>(u8"constrained_creation", false, nullptr);
    };
    ASSERT_TRUE(manager.registerType(registration));

    const vn::appfw::CreationResult refused = manager.create(vn::appfw::DocumentCreation{
      u8"constrained_creation", vn::appfw::CommandArguments::fromValues({ { vn::String(u8"count"), vn::appfw::CommandValue(7) } }) });
    EXPECT_EQ(refused.document, nullptr);
    EXPECT_NE(refused.reason.find(vn::String(u8"parameter --count expects integer in [1, 4]")), vn::String::npos)
      << refused.reason.as_std_str();
    EXPECT_EQ(made, 0) << "a value the declaration refuses never reaches the factory";

    const vn::appfw::CreationResult created = manager.create(vn::appfw::DocumentCreation{
      u8"constrained_creation", vn::appfw::CommandArguments::fromValues({ { vn::String(u8"count"), vn::appfw::CommandValue(3) } }) });
    EXPECT_NE(created.document, nullptr) << created.reason.as_std_str();
    EXPECT_EQ(made, 1);
}

// A declaration is registration data: the same rule a command's parameter table passes at registration also checks a
// document type's creation set, so a table no call could ever satisfy is refused where it enters, not at create().
TEST(DocumentTest, AnInvalidCreationDeclarationIsRefusedAtRegistration)
{
    vn::appfw::DocumentManager manager;

    int                              made = 0;
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = u8"broken_creation";
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name = u8"kind",
      .kind = vn::appfw::CommandParameterKind::Choice, // No choices: no value could ever fit.
    });
    registration.create = [&made](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        ++made;
        return std::make_unique<TestDocument>(u8"broken_creation", false, nullptr);
    };

    EXPECT_FALSE(manager.registerType(registration));
    EXPECT_FALSE(manager.isTypeRegistered(u8"broken_creation"));
    EXPECT_EQ(made, 0);

    // The declaration was refused, not the id: the same registration is accepted once the declaration is valid.
    registration.creation.parameters[0].choices = { u8"round" };
    EXPECT_TRUE(manager.registerType(registration));
    EXPECT_TRUE(manager.isTypeRegistered(u8"broken_creation"));
}

TEST(DocumentTest, TheNoValueCreateFormRefusesARequiredCreation)
{
    vn::appfw::DocumentManager manager;

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = u8"needs_a_name";
    registration.creation.parameters.push_back(vn::appfw::CommandParameter{
      .name        = u8"name",
      .kind        = vn::appfw::CommandParameterKind::String,
      .required    = true,
      .description = u8"the document's name",
    });
    registration.create = [](const vn::appfw::CommandArguments&) -> std::unique_ptr<vn::appfw::Document> {
        return std::make_unique<TestDocument>(u8"needs_a_name", false, nullptr);
    };
    ASSERT_TRUE(manager.registerType(registration));

    EXPECT_EQ(manager.create(u8"needs_a_name"), nullptr)
      << "create(type) 只说默认值：必填项无法凭空出现，所以它拒绝，日志写明原因";
    EXPECT_TRUE(manager.documents().empty());

    // 没有声明选择，也没有声明必填的类型，走同一个入口照旧能建。
    vn::appfw::DocumentManager plain;
    ASSERT_TRUE(registerTestType(plain, false, nullptr));
    ASSERT_NE(plain.create(kType), nullptr);
}

TEST(DocumentTest, TheTypeRegistryAnnouncesANewType)
{
    vn::appfw::DocumentManager manager;
    int                          announcements = 0;
    manager.types_changed.connect([&announcements](vn::appfw::DocumentManager&, vn::EventArgs&) { ++announcements; }).detach();

    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = u8"announced";
    ASSERT_TRUE(manager.registerType(registration));
    EXPECT_EQ(announcements, 1);

    // A refused registration changes nothing and fires nothing.
    EXPECT_FALSE(manager.registerType(registration));
    EXPECT_EQ(announcements, 1);
}

