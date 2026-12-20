// The close/quit rules that live in the framework:
//   1. the busy predicate reads the DECLARATION a chain was admitted under, not only the document its dispatch resolved;
//   2. a refusal comes back with the outcome, and a gate's sentence travels with it;
//   3. a command closes its own target after its execution, because the execution's own chain is what would refuse it;
//   4. the application's close question is asked only after the gate and the document's own rule refused, and its
//      answer is what turns that refusal into a close.
//
// See .ai/design/appfw-close-and-quit.md F1-F3, F8 and .ai/design/appfw-command-manager.md 2.8.

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>

#include <QCoreApplication>
#include <QStandardPaths>

#include <vine/String.hpp>
#include <vine/appfw/AppConfig.hpp>
#include <vine/appfw/Application.hpp>
#include <vine/appfw/Command.hpp>
#include <vine/appfw/CommandManager.hpp>
#include <vine/appfw/Document.hpp>
#include <vine/appfw/DocumentManager.hpp>
#include <vine/async/Task.hpp>

namespace
{

/**
 * @brief What one probe observed while its own frame was running.
 */
struct Observation
{
    bool         busy          = false; ///< isTargetBusy() for its own dispatch target.
    bool         closed_inside = false; ///< close() answered from inside the frame.
    bool         gate_refused  = false; ///< the refusal came from the gate, not the document.
    vn::String   reason;                ///< the gate's sentence, when it refused.
    vn::String   busy_name;             ///< busyCommandName() for the same document.
    bool         after_ran     = false; ///< the post-frame continuation ran.
    bool         after_closed  = false; ///< and the document was closed by it.
};

class ProbeDocument : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return u8"probe";
    }

    vn::String title() const override
    {
        return u8"probe document";
    }

    bool isDirty() const override
    {
        return false;
    }
};

vn::appfw::DocumentTypeRegistration probeType()
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id      = u8"probe";
    registration.display_name = u8"probe";
    registration.create       = [](const vn::appfw::CommandArguments&) { return std::make_unique<ProbeDocument>(); };
    return registration;
}

/**
 * @brief Closes its own dispatch target inside the frame and records what the gate said.
 */
class DeclaredProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static Observation s_observation;

    vn::String name() const override
    {
        return u8"probe_declared";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        auto* app       = context != nullptr ? context->application() : nullptr;
        auto* documents = app != nullptr ? app->documentManager() : nullptr;
        auto* manager   = app != nullptr ? app->commandManager() : nullptr;
        auto* document  = context != nullptr ? context->target().document : nullptr;

        s_observation.busy       = manager != nullptr && manager->isTargetBusy(document);
        s_observation.busy_name  = manager != nullptr ? manager->busyCommandName(document) : vn::String{};
        if (documents != nullptr && document != nullptr) {
            const vn::appfw::CloseResult outcome = documents->close(document);
            s_observation.closed_inside = outcome.isClosed();
            s_observation.gate_refused  = outcome.refusal() == vn::appfw::CloseRefusal::Gate;
            s_observation.reason        = outcome.reason();
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(DeclaredProbe, vn::appfw::Command)

/**
 * @brief The same probe with NO document declaration: it carries the dispatch target but does not share it.
 */
class UndeclaredProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static Observation s_observation;

    vn::String name() const override
    {
        return u8"probe_undeclared";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        auto* app      = context != nullptr ? context->application() : nullptr;
        auto* manager  = app != nullptr ? app->commandManager() : nullptr;
        auto* document = context != nullptr ? context->target().document : nullptr;

        s_observation.busy      = manager != nullptr && manager->isTargetBusy(document);
        s_observation.busy_name = manager != nullptr ? manager->busyCommandName(document) : vn::String{};
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(UndeclaredProbe, vn::appfw::Command)

/**
 * @brief Closes its own target once its execution has ended: the shape CloseDocumentCommand uses.
 */
class AfterExecutionProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static Observation s_observation;

    vn::String name() const override
    {
        return u8"probe_after_execution";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        auto* app       = context != nullptr ? context->application() : nullptr;
        auto* documents = app != nullptr ? app->documentManager() : nullptr;
        auto* document  = context != nullptr ? context->target().document : nullptr;
        if (documents != nullptr && document != nullptr) {
            const vn::appfw::DocumentId id = documents->documentId(document);
            context->afterExecution([documents, id] {
                s_observation.after_ran    = true;
                s_observation.after_closed = documents->close(id).isClosed();
            });
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(AfterExecutionProbe, vn::appfw::Command)

/**
 * @brief Defers a step that throws: the framework must contain it rather than end the process.
 */
class ThrowingStepProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static bool s_ran = false;

    vn::String name() const override
    {
        return u8"probe_throwing_step";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        if (context != nullptr) {
            context->afterExecution([] {
                s_ran = true;
                throw std::runtime_error("a deferred step threw");
            });
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(ThrowingStepProbe, vn::appfw::Command)

/**
 * @brief Declares the document and records what the chain answers while it runs as a CHILD.
 */
class DeclaredChild : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static Observation s_observation;

    vn::String name() const override
    {
        return u8"probe_child";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        auto* app      = context != nullptr ? context->application() : nullptr;
        auto* manager  = app != nullptr ? app->commandManager() : nullptr;
        auto* document = context != nullptr ? context->target().document : nullptr;

        s_observation.busy      = manager != nullptr && manager->isTargetBusy(document);
        s_observation.busy_name = manager != nullptr ? manager->busyCommandName(document) : vn::String{};
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(DeclaredChild, vn::appfw::Command)

/**
 * @brief Declares nothing and runs the declaring child: the chain must absorb the child's declaration.
 */
class UndeclaredParent : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    vn::String name() const override
    {
        return u8"probe_parent";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        co_return co_await context->executeChild(u8"probe_child");
    }
};

VN_OBJECT_META_IMPL(UndeclaredParent, vn::appfw::Command)

/**
 * @brief Fixture: the process' Application, a registered document type and one open document.
 */
class CloseAndQuitTest : public ::testing::Test {
  protected:
    void SetUp() override
    {
        QStandardPaths::setTestModeEnabled(true);
        DeclaredProbe::s_observation          = {};
        UndeclaredProbe::s_observation        = {};
        AfterExecutionProbe::s_observation    = {};
        DeclaredChild::s_observation          = {};

        static char  arg0[] = "test_appfw";
        static char* argv[] = { arg0, nullptr };

        vn::appfw::AppConfig config;
        config.name               = u8"test_close_and_quit";
        config.config_persistence = vn::appfw::ConfigPersistence::None;
        config.plugins.load       = false;

        app = std::make_unique<vn::appfw::Application>(config, 1, argv);
        documents = app->documentManager();
        manager   = app->commandManager();
    }

    void TearDown() override
    {
        app.reset();
    }

    std::unique_ptr<vn::appfw::Application> app;
    vn::appfw::DocumentManager*             documents = nullptr;
    vn::appfw::CommandManager*              manager   = nullptr;
};

TEST_F(CloseAndQuitTest, ADeclaredTargetMakesTheDocumentBusyAndTheLockedOutCommandIsNamed)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<DeclaredProbe>(u8"probe_declared"));

    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_declared", target).status(), vn::appfw::CommandStatus::Success);

    EXPECT_TRUE(DeclaredProbe::s_observation.busy) << "the chain declared the document it is acting on";
    EXPECT_EQ(DeclaredProbe::s_observation.busy_name, vn::String(u8"probe_declared"))
        << "a refusal can name the work instead of saying 'a command'";
    EXPECT_FALSE(DeclaredProbe::s_observation.closed_inside) << "a command cannot close the document its own frame borrows";
    EXPECT_TRUE(DeclaredProbe::s_observation.gate_refused) << "the refusal is the gate's, not the document's";
    EXPECT_FALSE(DeclaredProbe::s_observation.reason.empty()) << "the gate's sentence travels with the outcome";
    EXPECT_EQ(documents->documents().size(), 1u);
}

TEST_F(CloseAndQuitTest, AnUndeclaredCommandDoesNotMakeItsDispatchTargetBusy)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<UndeclaredProbe>(u8"probe_undeclared"));

    // The GUI resolves the current document into every dispatch target, so this command carries one it never declared.
    // Admission admitted it BECAUSE it does not share the document; the close gate must read the same fact.
    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_undeclared", target).status(), vn::appfw::CommandStatus::Success);

    EXPECT_FALSE(UndeclaredProbe::s_observation.busy) << "no declaration, no shared document";
    EXPECT_TRUE(UndeclaredProbe::s_observation.busy_name.empty());
}

TEST_F(CloseAndQuitTest, ACommandClosesItsOwnTargetAfterItsExecution)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<AfterExecutionProbe>(u8"probe_after_execution"));

    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_after_execution", target).status(), vn::appfw::CommandStatus::Success);

    // The continuation is posted to the application thread; drive the queue so it runs.
    QCoreApplication::processEvents();

    EXPECT_TRUE(AfterExecutionProbe::s_observation.after_ran);
    EXPECT_TRUE(AfterExecutionProbe::s_observation.after_closed) << "with the execution gone, the gate allows the close";
    EXPECT_TRUE(documents->documents().empty());
}

TEST_F(CloseAndQuitTest, AStaleIdNeverClosesAnotherDocument)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* first = documents->create(u8"probe");
    ASSERT_NE(first, nullptr);
    const vn::appfw::DocumentId first_id = documents->documentId(first);
    ASSERT_NE(first_id, 0u);
    ASSERT_TRUE(documents->close(first).isClosed());

    // A deferred step carries the id, not the pointer. The allocator may hand the first address to the next document,
    // and closing that address later would destroy a document the caller never named.
    vn::appfw::Document* second = documents->create(u8"probe");
    ASSERT_NE(second, nullptr);
    const vn::appfw::CloseResult stale = documents->close(first_id);
    EXPECT_FALSE(stale.isClosed()) << "an id issued to a closed document names nothing";
    EXPECT_EQ(stale.refusal(), vn::appfw::CloseRefusal::NotOpen);
    ASSERT_EQ(documents->documents().size(), 1u);
    EXPECT_EQ(documents->documents().front(), second) << "the new document stays open";
}

TEST_F(CloseAndQuitTest, AnIdThatWasNeverIssuedIsNotOpen)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);

    const vn::appfw::CloseResult outcome = documents->close(vn::appfw::DocumentId{ 0x7FFFFFFF'FFFFFFFFull });
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::NotOpen);
    ASSERT_EQ(documents->documents().size(), 1u);
    EXPECT_EQ(documents->documents().front(), document);
}

TEST_F(CloseAndQuitTest, ADeferredStepThatThrowsIsContained)
{
    ASSERT_TRUE(manager->registerCommand<ThrowingStepProbe>(u8"probe_throwing_step"));
    ThrowingStepProbe::s_ran = false;

    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_throwing_step").status(), vn::appfw::CommandStatus::Success);
    QCoreApplication::processEvents();

    // The step ran, threw, and the process is still here: a step runs after its frame, where there is no caller left to
    // hand an exception to, so the framework contains it the way it contains an event handler.
    EXPECT_TRUE(ThrowingStepProbe::s_ran);
}

TEST_F(CloseAndQuitTest, ANestedChildsDeclarationCountsForTheWholeChain)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<UndeclaredParent>(u8"probe_parent"));
    ASSERT_TRUE(manager->registerCommand<DeclaredChild>(u8"probe_child"));

    // The root declares nothing (so admission admitted it beside a running task), but the child it runs declares the
    // document: from that moment the chain shares it and a close must be refused.
    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_parent", target).status(), vn::appfw::CommandStatus::Success);

    EXPECT_TRUE(DeclaredChild::s_observation.busy) << "a declaring child makes the chain share the document";
    EXPECT_EQ(DeclaredChild::s_observation.busy_name, vn::String(u8"probe_child")) << "the innermost frame names the work";
}

TEST(DocumentCloseTest, ASuccessfulCloseCarriesNoReason)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(probeType()));
    vn::appfw::Document* document = manager.create(u8"probe");
    ASSERT_NE(document, nullptr);

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_TRUE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::None);
    EXPECT_TRUE(outcome.reason().empty());
}

TEST(DocumentCloseTest, AGateRefusalCarriesItsSentence)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(probeType()));
    vn::appfw::Document* document = manager.create(u8"probe");
    ASSERT_NE(document, nullptr);
    manager.setCloseGate([](const vn::appfw::Document*) {
        return vn::appfw::CloseAnswer::refuse(vn::String(u8"a command is acting on this document"));
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Gate);
    EXPECT_EQ(outcome.reason(), vn::String(u8"a command is acting on this document"));
    EXPECT_EQ(manager.documents().size(), 1u) << "a refusal changes nothing";
}

TEST(DocumentCloseTest, AGateMayRefuseSilently)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(probeType()));
    vn::appfw::Document* document = manager.create(u8"probe");
    ASSERT_NE(document, nullptr);
    manager.setCloseGate([](const vn::appfw::Document*) { return vn::appfw::CloseAnswer::cancel(); });

    // One answer type for every close rule: a rule that has nothing to say refuses silently, which a `String` whose
    // empty value meant "allowed" could not express.
    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Gate);
    EXPECT_TRUE(outcome.reason().empty());
}

TEST(DocumentCloseTest, ADocumentVetoCarriesNoFrameworkSentence)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(probeType()));
    vn::appfw::Document* document = manager.create(u8"probe");
    ASSERT_NE(document, nullptr);

    // The base canClose() answers !isDirty(); make the document dirty by its own means (the probe type is clean), so
    // the veto is exercised through a gate that refuses nothing and a document that says no.
    struct VetoDocument : public vn::appfw::Document
    {
        vn::String typeId() const override
        {
            return u8"veto";
        }
        vn::String title() const override
        {
            return u8"veto";
        }
        bool isDirty() const override
        {
            return true;
        }
    };
    vn::appfw::DocumentTypeRegistration veto;
    veto.type_id = u8"veto";
    veto.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<VetoDocument>(); };
    ASSERT_TRUE(manager.registerType(veto));
    vn::appfw::Document* vetoed = manager.create(u8"veto");
    ASSERT_NE(vetoed, nullptr);

    const vn::appfw::CloseResult outcome = manager.close(vetoed);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Document);
    EXPECT_TRUE(outcome.reason().empty()) << "what to say about its own veto is the document type's business";
}

namespace
{

/**
 * @brief A document whose own rule refuses a close: the base rule sees a dirty document and says no.
 */
class DirtyDocument : public vn::appfw::Document {
  public:
    vn::String typeId() const override
    {
        return u8"dirty";
    }

    vn::String title() const override
    {
        return u8"dirty document";
    }

    bool isDirty() const override
    {
        return true;
    }
};

vn::appfw::DocumentTypeRegistration dirtyType()
{
    vn::appfw::DocumentTypeRegistration registration;
    registration.type_id = u8"dirty";
    registration.create  = [](const vn::appfw::CommandArguments&) { return std::make_unique<DirtyDocument>(); };
    return registration;
}

} // namespace

TEST(DocumentCloseTest, ACleanDocumentIsNeverQuestioned)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(probeType()));
    vn::appfw::Document* document = manager.create(u8"probe");
    ASSERT_NE(document, nullptr);

    int asked = 0;
    manager.setCloseQuestion([&asked](vn::appfw::Document&) {
        ++asked;
        return vn::appfw::CloseAnswer::allow();
    });

    EXPECT_TRUE(manager.close(document).isClosed());
    EXPECT_EQ(asked, 0) << "a document that may close silently has nothing to ask about";
}

TEST(DocumentCloseTest, TheQuestionAnswersTheDocumentsOwnRefusal)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);

    int         asked = 0;
    vn::String  about;
    manager.setCloseQuestion([&asked, &about](vn::appfw::Document& asked_about) {
        ++asked;
        about = asked_about.title();
        // The application settled the refusal: it saved the document, or the user discarded it.
        return vn::appfw::CloseAnswer::allow();
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_TRUE(outcome.isClosed());
    EXPECT_EQ(asked, 1) << "one close request asks once";
    EXPECT_EQ(about, vn::String(u8"dirty document")) << "the question is asked about the document that refused";
    EXPECT_TRUE(outcome.reason().empty()) << "a question's answer carries no sentence";
}

TEST(DocumentCloseTest, ACancelledQuestionLeavesTheDocumentOpenAndSaysNothing)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager.setCurrent(document));

    manager.setCloseQuestion([](vn::appfw::Document&) { return vn::appfw::CloseAnswer::cancel(); });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Question)
      << "the refusal came from the question, not from the document's own rule";
    EXPECT_TRUE(outcome.reason().empty()) << "the user cancelled: nothing to explain";
    EXPECT_EQ(manager.documents().size(), 1u) << "a refusal changes nothing";
    EXPECT_EQ(manager.current(), document) << "and the selection stays what it was";
}

TEST(DocumentCloseTest, AQuestionThatStatesAReasonCarriesIt)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);

    // A question that could not settle the refusal (its write failed) has something to say, and one answer type is
    // what lets that sentence reach the caller the same way the gate's does.
    manager.setCloseQuestion([](vn::appfw::Document&) {
        return vn::appfw::CloseAnswer::refuse(vn::String(u8"the file could not be written"));
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Question);
    EXPECT_EQ(outcome.reason(), vn::String(u8"the file could not be written"))
      << "a rule's sentence travels in the outcome, whichever rule refused";
}

TEST(DocumentCloseTest, TheGateIsAskedBeforeTheQuestion)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);

    int asked = 0;
    manager.setCloseGate([](const vn::appfw::Document*) {
        return vn::appfw::CloseAnswer::refuse(vn::String(u8"a command is acting on this document"));
    });
    manager.setCloseQuestion([&asked](vn::appfw::Document&) {
        ++asked;
        return vn::appfw::CloseAnswer::allow();
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Gate) << "work still acting on the document is answered first";
    EXPECT_EQ(outcome.reason(), vn::String(u8"a command is acting on this document"));
    EXPECT_EQ(asked, 0) << "a save asked now would promise content that command may still change";
}

TEST(DocumentCloseTest, AWorkStartedWhileTheQuestionWasOpenRefusesTheClose)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);

    // The question stands for the modal it runs: while the user answers, the event loop is live, so a chain can start
    // acting on this document. The gate reads that same fact both times, and its SECOND answer is what stops the close
    // - destroying what the new chain holds is the lifetime defect the gate exists to prevent.
    bool busy  = false;
    int  asked = 0;
    manager.setCloseGate([&busy](const vn::appfw::Document*) {
        return busy ? vn::appfw::CloseAnswer::refuse(vn::String(u8"a command is acting on this document"))
                    : vn::appfw::CloseAnswer::allow();
    });
    manager.setCloseQuestion([&busy, &asked](vn::appfw::Document&) {
        ++asked;
        busy = true; // a chain was dispatched while the dialog was open
        return vn::appfw::CloseAnswer::allow(); // and the user's Save answer itself succeeded
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_FALSE(outcome.isClosed()) << "the gate's answer from before the question is stale by construction";
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::Gate);
    EXPECT_EQ(outcome.reason(), vn::String(u8"a command is acting on this document"));
    EXPECT_EQ(asked, 1) << "the question is asked once; the gate is what is asked again";
    EXPECT_EQ(manager.documents().size(), 1u) << "a refusal changes nothing";
}

TEST(DocumentCloseTest, ADocumentClosedWhileTheQuestionWasOpenAnswersNotOpen)
{
    vn::appfw::DocumentManager manager;
    ASSERT_TRUE(manager.registerType(dirtyType()));
    vn::appfw::Document* document = manager.create(u8"dirty");
    ASSERT_NE(document, nullptr);

    // A close delivered from the question's own event loop: it re-enters the question, answers it, and ends the
    // document. The outer request is still holding what it resolved before the question, so it must not use it after.
    int  nested       = 0;
    bool inner_closed = false;
    manager.setCloseQuestion([&manager, &nested, &inner_closed, document](vn::appfw::Document&) {
        if (nested++ == 0) {
            inner_closed = manager.close(document).isClosed();
        }
        return vn::appfw::CloseAnswer::allow();
    });

    const vn::appfw::CloseResult outcome = manager.close(document);
    EXPECT_TRUE(inner_closed) << "the nested request closed the document";
    EXPECT_FALSE(outcome.isClosed());
    EXPECT_EQ(outcome.refusal(), vn::appfw::CloseRefusal::NotOpen)
      << "the document this request was asking about is gone; the id stops matching instead of naming a later one";
    EXPECT_TRUE(manager.documents().empty());
}

/**
 * @brief Declares CommandFlags::TopLevelOnly: its body must not run when a parent starts it.
 */
class TopLevelOnlyProbe : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static bool s_ran = false;

    vn::String name() const override
    {
        return u8"probe_top_level_only";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::TopLevelOnly;
    }

    vn::appfw::CommandRequirements requirements() const override
    {
        vn::appfw::CommandRequirements declared;
        declared.needs_document = true;
        return declared;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext*) override
    {
        s_ran = true;
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(TopLevelOnlyProbe, vn::appfw::Command)

/**
 * @brief Runs one child by name and records both the child's result and what the chain answers once it returned.
 */
class ParentOfOneChild : public vn::appfw::Command {
    VN_OBJECT_META_DECL;

  public:
    inline static vn::String               s_child;
    inline static vn::appfw::CommandStatus s_child_status      = vn::appfw::CommandStatus::Success;
    inline static vn::String               s_child_message;
    inline static bool                     s_busy_after_child = false;

    vn::String name() const override
    {
        return u8"probe_parent_of_one_child";
    }

    vn::String group() const override
    {
        return u8"Test";
    }

    vn::appfw::CommandFlags flags() const override
    {
        return vn::appfw::CommandFlags::None;
    }

    vn::async::Task<vn::appfw::CommandResult> execute(vn::appfw::CommandExecutionContext* context) override
    {
        const vn::appfw::CommandResult child = co_await context->executeChild(s_child);
        s_child_status                       = child.status();
        s_child_message                      = child.message();
        if (auto* app = context->application(); app != nullptr) {
            if (auto* manager = app->commandManager(); manager != nullptr) {
                s_busy_after_child = manager->isTargetBusy(context->target().document);
            }
        }
        co_return vn::appfw::CommandResult(vn::appfw::CommandStatus::Success);
    }
};

VN_OBJECT_META_IMPL(ParentOfOneChild, vn::appfw::Command)

TEST_F(CloseAndQuitTest, AChildsDeclarationOutlivesItsFrame)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<ParentOfOneChild>(u8"probe_parent_of_one_child"));
    ASSERT_TRUE(manager->registerCommand<DeclaredChild>(u8"probe_child"));
    ParentOfOneChild::s_child            = u8"probe_child";
    ParentOfOneChild::s_child_status     = vn::appfw::CommandStatus::Success;
    ParentOfOneChild::s_busy_after_child = false;

    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_parent_of_one_child", target).status(), vn::appfw::CommandStatus::Success);

    EXPECT_EQ(ParentOfOneChild::s_child_status, vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(ParentOfOneChild::s_busy_after_child) << "the declaration belongs to the chain, not to the child's frame";
}

TEST_F(CloseAndQuitTest, ATopLevelOnlyCommandRefusesANestedRun)
{
    ASSERT_TRUE(documents->registerType(probeType()));
    vn::appfw::Document* document = documents->create(u8"probe");
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(manager->registerCommand<ParentOfOneChild>(u8"probe_parent_of_one_child"));
    ASSERT_TRUE(manager->registerCommand<TopLevelOnlyProbe>(u8"probe_top_level_only"));
    ParentOfOneChild::s_child        = u8"probe_top_level_only";
    ParentOfOneChild::s_child_status = vn::appfw::CommandStatus::Success;
    TopLevelOnlyProbe::s_ran         = false;

    vn::appfw::CommandTarget target;
    target.document = document;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_parent_of_one_child", target).status(), vn::appfw::CommandStatus::Success);

    // The place of the CALL is the missing fact, so the child answers an explanation rather than a failure, never runs,
    // and leaves the document alone.
    EXPECT_EQ(ParentOfOneChild::s_child_status, vn::appfw::CommandStatus::NotApplicable);
    EXPECT_FALSE(ParentOfOneChild::s_child_message.empty());
    EXPECT_FALSE(TopLevelOnlyProbe::s_ran) << "a refused nested run never reaches the body";
    EXPECT_EQ(documents->documents().size(), 1u);

    TopLevelOnlyProbe::s_ran = false;
    EXPECT_EQ(manager->executeCommandAndWait(u8"probe_top_level_only", target).status(), vn::appfw::CommandStatus::Success);
    EXPECT_TRUE(TopLevelOnlyProbe::s_ran) << "starting it from the top level is exactly how it is meant to run";
}

} // namespace
