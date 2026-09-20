#include "powercommscada/app/ModuleRegistry.h"

#include "powercommscada/alarm/Module.h"
#include "powercommscada/control/Module.h"
#include "powercommscada/diagnostics/Module.h"
#include "powercommscada/equipment/Module.h"
#include "powercommscada/event/Module.h"
#include "powercommscada/history/Module.h"
#include "powercommscada/identity/Module.h"
#include "powercommscada/integration/forward/Module.h"
#include "powercommscada/integration/powercore/Module.h"
#include "powercommscada/persistence/Module.h"
#include "powercommscada/project/Module.h"
#include "powercommscada/realtime/Module.h"
#include "powercommscada/rules/Module.h"
#include "powercommscada/screens/Module.h"

#include <QTest>

#include <array>

using powercommscada::app::ModuleDescriptor;
using powercommscada::app::ModuleRegistry;
using powercommscada::app::makeSkeletonModule;

class TestModuleRegistry : public QObject
{
    Q_OBJECT

private slots:
    void startsDependenciesBeforeConsumersAndStopsInReverse();
    void rejectsDuplicateAndMissingDependencies();
    void rejectsDependencyCycle();
    void rollsBackStartedModulesWhenStartupFails();
    void architectureSkeletonComposes();
};

void TestModuleRegistry::startsDependenciesBeforeConsumersAndStopsInReverse()
{
    ModuleRegistry registry;
    QStringList events;

    ModuleDescriptor consumer = makeSkeletonModule(QStringLiteral("consumer"),
                                                    {QStringLiteral("foundation")});
    consumer.start = [&events](QString *) {
        events.push_back(QStringLiteral("start:consumer"));
        return true;
    };
    consumer.stop = [&events]() { events.push_back(QStringLiteral("stop:consumer")); };

    ModuleDescriptor foundation = makeSkeletonModule(QStringLiteral("foundation"));
    foundation.start = [&events](QString *) {
        events.push_back(QStringLiteral("start:foundation"));
        return true;
    };
    foundation.stop = [&events]() { events.push_back(QStringLiteral("stop:foundation")); };

    QVERIFY(registry.add(std::move(consumer)));
    QVERIFY(registry.add(std::move(foundation)));
    QString error;
    QVERIFY2(registry.startAll(&error), qPrintable(error));
    QCOMPARE(events,
             QStringList({QStringLiteral("start:foundation"), QStringLiteral("start:consumer")}));
    QCOMPARE(registry.startedModuleIds(),
             QStringList({QStringLiteral("foundation"), QStringLiteral("consumer")}));

    registry.stopAll();
    QCOMPARE(events,
             QStringList({QStringLiteral("start:foundation"), QStringLiteral("start:consumer"),
                          QStringLiteral("stop:consumer"), QStringLiteral("stop:foundation")}));
}

void TestModuleRegistry::rejectsDuplicateAndMissingDependencies()
{
    ModuleRegistry registry;
    QString error;
    QVERIFY(registry.add(makeSkeletonModule(QStringLiteral("one"))));
    QVERIFY(!registry.add(makeSkeletonModule(QStringLiteral("one")), &error));
    QVERIFY(error.contains(QStringLiteral("重复")));

    ModuleRegistry missing;
    QVERIFY(missing.add(makeSkeletonModule(QStringLiteral("consumer"),
                                           {QStringLiteral("missing")})));
    QVERIFY(!missing.startAll(&error));
    QVERIFY(error.contains(QStringLiteral("未注册")));
}

void TestModuleRegistry::rejectsDependencyCycle()
{
    ModuleRegistry registry;
    QVERIFY(registry.add(makeSkeletonModule(QStringLiteral("a"), {QStringLiteral("b")})));
    QVERIFY(registry.add(makeSkeletonModule(QStringLiteral("b"), {QStringLiteral("a")})));

    QString error;
    QVERIFY(!registry.startAll(&error));
    QVERIFY(error.contains(QStringLiteral("循环")));
    QVERIFY(registry.startedModuleIds().isEmpty());
}

void TestModuleRegistry::rollsBackStartedModulesWhenStartupFails()
{
    ModuleRegistry registry;
    QStringList events;

    ModuleDescriptor first = makeSkeletonModule(QStringLiteral("first"));
    first.start = [&events](QString *) {
        events.push_back(QStringLiteral("start:first"));
        return true;
    };
    first.stop = [&events]() { events.push_back(QStringLiteral("stop:first")); };

    ModuleDescriptor second = makeSkeletonModule(QStringLiteral("second"),
                                                  {QStringLiteral("first")});
    second.start = [&events](QString *error) {
        events.push_back(QStringLiteral("start:second"));
        if (error)
            *error = QStringLiteral("expected failure");
        return false;
    };

    QVERIFY(registry.add(std::move(first)));
    QVERIFY(registry.add(std::move(second)));
    QString error;
    QVERIFY(!registry.startAll(&error));
    QVERIFY(error.contains(QStringLiteral("expected failure")));
    QCOMPARE(events,
             QStringList({QStringLiteral("start:first"), QStringLiteral("start:second"),
                          QStringLiteral("stop:first")}));
    QVERIFY(registry.startedModuleIds().isEmpty());
}

void TestModuleRegistry::architectureSkeletonComposes()
{
    ModuleRegistry registry;
    const std::array modules = {
        powercommscada::persistence::createModule(),
        powercommscada::identity::createModule(),
        powercommscada::project::createModule(),
        powercommscada::equipment::createModule(),
        powercommscada::integration::powercore::createModule(),
        powercommscada::integration::forward_::createModule(),
        powercommscada::realtime::createModule(),
        powercommscada::alarm::createModule(),
        powercommscada::event::createModule(),
        powercommscada::history::createModule(),
        powercommscada::control::createModule(),
        powercommscada::rules::createModule(),
        powercommscada::screens::createModule(),
        powercommscada::diagnostics::createModule(),
    };

    QString error;
    for (auto module : modules)
        QVERIFY2(registry.add(std::move(module), &error), qPrintable(error));

    QCOMPARE(registry.registeredModuleIds().size(), 14);
    QVERIFY2(registry.startAll(&error), qPrintable(error));
    QCOMPARE(registry.startedModuleIds().size(), 14);
    QVERIFY(registry.startedModuleIds().indexOf(QStringLiteral("persistence"))
            < registry.startedModuleIds().indexOf(QStringLiteral("identity")));
    QVERIFY(registry.startedModuleIds().indexOf(QStringLiteral("integration.forward"))
            < registry.startedModuleIds().indexOf(QStringLiteral("control")));
    registry.stopAll();
}

QTEST_APPLESS_MAIN(TestModuleRegistry)

#include "test_module_registry.moc"
