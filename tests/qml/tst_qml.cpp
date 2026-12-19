#include "../support/DialogWindowSupport.h"
#include "../support/TestWindowManager.h"
#include <CaliburnMicroQt/Conductor.h>
#include <CaliburnMicroQt/ConfirmActionViewModel.h>
#include <CaliburnMicroQt/WindowManager.h>
#include <ShellViewModel.h>
#include <ViewModelComposition.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <QFile>
#include <QLibraryInfo>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlExtensionPlugin>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QtTest>
#include <QRegularExpression>
#include <stdexcept>
#include <memory>

Q_IMPORT_QML_PLUGIN(CaliburnMicroQtPlugin)
Q_IMPORT_QML_PLUGIN(CaliburnExampleModulePlugin)


static HomeViewModelFactory makeHomeFactory(
        std::shared_ptr<CounterService> service = std::make_shared<CounterService>())
{
    return [service] { return std::make_unique<HomeViewModel>(service, testWindows()); };
}

static DetailViewModelFactory makeDetailFactory(
        std::shared_ptr<CounterService> service = std::make_shared<CounterService>())
{
    return [service] { return std::make_unique<DetailViewModel>(service, testWindows()); };
}

class UnknownVm : public ViewModelBase { Q_OBJECT };
class MissingResourceVm : public ViewModelBase { Q_OBJECT };
class WrongTypeVm : public ViewModelBase { Q_OBJECT };
class MissingPropertyVm : public ViewModelBase { Q_OBJECT };
class MissingRequiredVm : public ViewModelBase { Q_OBJECT };
class NonVisualVm : public ViewModelBase { Q_OBJECT };
class SyntaxVm : public ViewModelBase { Q_OBJECT };
class MismatchVm : public ViewModelBase { Q_OBJECT };
// 验证业务 QObject 可以继承无 Q_OBJECT 的泛型层，并保留基类属性。
class HomeConductor : public Conductor<HomeViewModel> { Q_OBJECT };

// 仅允许 Qt 安装模块和内嵌资源，防止测试从构建目录的 QML 副本加载。
static void useEmbeddedModules(QQmlEngine &engine)
{
    engine.setImportPathList({QStringLiteral("qrc:/qt/qml"),
                              QLibraryInfo::path(QLibraryInfo::QmlImportsPath)});
}

static QQuickItem *homeItem(QQuickWindow *window)
{
    auto *host = window->findChild<QQuickItem *>(QStringLiteral("homeHost"));
    return host ? host->property("item").value<QQuickItem *>() : nullptr;
}

static bool displaysHome(QQuickWindow *window, HomeViewModel *model)
{
    auto *item = homeItem(window);
    return item && item->property("viewModel").value<QObject *>() == model;
}

static void acceptDialog(QQuickWindow *window)
{
    auto *button = dialogControl(window, QStringLiteral("dialogAccept"));
    QVERIFY(button);
    QTest::mouseClick(button->window(), Qt::LeftButton, Qt::NoModifier,
                     button->mapToScene(QPointF(button->width()/2, button->height()/2)).toPoint());
    QTRY_VERIFY(!dialogWindow(window));
    QCoreApplication::processEvents(); // 执行排队的所属窗口焦点恢复。
}

class QmlTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QVERIFY(ViewLocator::addSearchRoot({QUrl(QStringLiteral("qrc:/qt/qml/CaliburnExample/"))}));
        QVERIFY(ViewLocator::registerView<MissingResourceVm>(QUrl(QStringLiteral("qrc:/tests/missing.qml"))));
        QVERIFY(ViewLocator::registerView<WrongTypeVm>(QUrl(QStringLiteral("qrc:/qt/qml/CaliburnExample/views/HomeView.qml"))));
        QVERIFY(ViewLocator::registerView<MissingPropertyVm>(QUrl(QStringLiteral("qrc:/tests/fixtures/MissingProperty.qml"))));
        QVERIFY(ViewLocator::registerView<MissingRequiredVm>(QUrl(QStringLiteral("qrc:/tests/fixtures/MissingRequired.qml"))));
        QVERIFY(ViewLocator::registerView<NonVisualVm>(QUrl(QStringLiteral("qrc:/tests/fixtures/NonVisual.qml"))));
        QVERIFY(ViewLocator::registerView<SyntaxVm>(QUrl(QStringLiteral("qrc:/tests/fixtures/SyntaxError.qml"))));
        QVERIFY(ViewLocator::registerView<MismatchVm>(QUrl(QStringLiteral("qrc:/tests/fixtures/Mismatch.qml"))));
        QVERIFY(ViewLocator::freeze());
    }

    void registeredTypesAreNotCreatable_data()
    {
        QTest::addColumn<QByteArray>("source");
        QTest::newRow("windowManager") << QByteArray("import Caliburn.Micro.Qt 1.0; WindowManager {}");
        QTest::newRow("windowInterface") << QByteArray("import Caliburn.Micro.Qt 1.0; IWindowManager {}");
        QTest::newRow("confirmation") << QByteArray("import Caliburn.Micro.Qt 1.0; ConfirmActionViewModel {}");
        QTest::newRow("framework") << QByteArray("import Caliburn.Micro.Qt 1.0; ViewModelBase {}");
        QTest::newRow("example") << QByteArray("import CaliburnExample 1.0; ShellViewModel {}");
        QTest::newRow("detail") << QByteArray("import CaliburnExample 1.0; DetailViewModel {}");
        QTest::newRow("collection") << QByteArray("import Caliburn.Micro.Qt 1.0; ConductorCollectionOneActiveBase {}");
        QTest::newRow("conductorBase") << QByteArray("import Caliburn.Micro.Qt 1.0; ConductorBase {}");
        QTest::newRow("activeItemBase") << QByteArray("import Caliburn.Micro.Qt 1.0; ConductorBaseWithActiveItem {}");
        QTest::newRow("conductor") << QByteArray("import Caliburn.Micro.Qt 1.0; ConductorSingleItem {}");
        QTest::newRow("screen") << QByteArray("import Caliburn.Micro.Qt 1.0; ScreenViewModel {}");
        QTest::newRow("home") << QByteArray("import CaliburnExample 1.0; HomeViewModel {}");
    }

    void registryIsNotPublic()
    {
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent removed(&engine);
        removed.setData("import Caliburn.Micro.Qt 1.0; ViewRegistry {}", QUrl());
        QVERIFY(removed.isError());
        QVERIFY(removed.errorString().contains("ViewRegistry is not a type"));
        auto *locator = engine.singletonInstance<ViewLocator *>("Caliburn.Micro.Qt", "ViewLocator");
        QVERIFY(locator);
        QCOMPARE(locator->metaObject()->indexOfMethod("freeze()"), -1);
        QCOMPARE(locator->metaObject()->indexOfMethod("addSearchRoot(ViewSearchRoot)"), -1);
    }

    void registeredTypesAreNotCreatable()
    {
        QFETCH(QByteArray, source);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData(source, QUrl());
        QVERIFY(component.isError());
        QVERIFY2(component.errorString().contains(QStringLiteral("created"), Qt::CaseInsensitive), qPrintable(component.errorString()));
    }

    void hostStatesAreCreatable_data()
    {
        QTest::addColumn<QByteArray>("source");
        QTest::addColumn<bool>("dialog");
        QTest::newRow("view") << QByteArray("import Caliburn.Micro.Qt 1.0; ViewHostState {}") << false;

    }

    void hostStatesAreCreatable()
    {
        QFETCH(QByteArray, source);
        QFETCH(bool, dialog);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData(source, QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> state(component.create());
        QVERIFY2(state, qPrintable(component.errorString()));
        QVERIFY(!state->property("model").value<QObject *>());
        const auto property = [&](const char *name) {
            return state->metaObject()->property(state->metaObject()->indexOfProperty(name));
        };
        QCOMPARE(property("model").isWritable(), !dialog);
        if (dialog) {
            QVERIFY(property("available").isWritable());
            QVERIFY(property("manager").isWritable());
            QVERIFY(!property("requestId").isWritable());
            QVERIFY(!state->property("available").toBool());
            QVERIFY(!state->property("manager").value<QObject *>());
            QCOMPARE(state->property("requestId").toString(), QString());
        }
    }

    void requiredTypedInjection()
    {
        HomeViewModel vm(std::make_shared<CounterService>(), testWindows());
        QQmlEngine::setObjectOwnership(&vm, QQmlEngine::CppOwnership);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent missing(&engine);
        missing.setData("import QtQuick; import CaliburnExample 1.0; Item { required property HomeViewModel viewModel }", QUrl());
        QVERIFY2(missing.isReady(), qPrintable(missing.errorString()));
        std::unique_ptr<QObject> absent(missing.create());
        QVERIFY(!absent);
        QVERIFY(missing.errorString().contains(QStringLiteral("Required property")));

        QQmlComponent typed(&engine);
        typed.setData("import QtQuick; import Caliburn.Micro.Qt 1.0; import CaliburnExample 1.0; Item { required property HomeViewModel viewModel; property ViewModelBase base: viewModel }", QUrl());
        QVERIFY2(typed.isReady(), qPrintable(typed.errorString()));
        std::unique_ptr<QObject> object(typed.createWithInitialProperties({{"viewModel", QVariant::fromValue(&vm)}}));
        QVERIFY2(object, qPrintable(typed.errorString()));
        QCOMPARE(object->property("viewModel").value<QObject *>(), &vm);
        QCOMPARE(object->property("base").value<QObject *>(), &vm);
        QCOMPARE(QQmlEngine::objectOwnership(&vm), QQmlEngine::CppOwnership);
    }

    void registrySharedAcrossEngines()
    {
        HomeViewModel home(std::make_shared<CounterService>(), testWindows());
        QPointer<HomeViewModel> weak = &home;
        const QUrl expected = ViewLocator::viewUrl(&home);
        QPointer<ViewLocator> firstSingleton;
        for (int i = 0; i < 2; ++i) {
            QQmlEngine engine;
            useEmbeddedModules(engine);
            auto *registry = engine.singletonInstance<ViewLocator *>("Caliburn.Micro.Qt", "ViewLocator");
            QVERIFY(registry);
            QCOMPARE(registry->resolve(&home), expected);
            if (i == 0)
                firstSingleton = registry;
            else
                QVERIFY(!firstSingleton);
        }
        QVERIFY(weak);
    }

    void hostIdentityAndLifetime()
    {
        auto original = std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows());
        auto replacement = std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows());
        for (auto *vm : {original.get(), replacement.get()})
            QQmlEngine::setObjectOwnership(vm, QQmlEngine::CppOwnership);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine);
        component.setData("import QtQuick; import Caliburn.Micro.Qt 1.0; ViewHost { width: 400; height: 340 }", QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> host(component.createWithInitialProperties({{"model", QVariant::fromValue(original.get())}}));
        QVERIFY2(host, qPrintable(component.errorString()));
        const auto currentItem = [&] { return host->property("item").value<QQuickItem *>(); };
        QVERIFY(currentItem());
        QCOMPARE(currentItem()->property("viewModel").value<QObject *>(), original.get());
        QVERIFY(host->property("errorString").toString().isEmpty());
        QVERIFY(!original->isInitialized());
        QVERIFY(!original->isActive());
        QPointer<QQuickItem> oldItem = currentItem();
        original->add(2);
        QCOMPARE(currentItem(), oldItem.data());
        QCOMPARE(currentItem()->findChild<QQuickItem *>("messageLabel")->property("text").toString(), QStringLiteral("已点击 2 次"));
        QVERIFY(host->setProperty("model", QVariant::fromValue(replacement.get())));
        QVERIFY(currentItem());
        QVERIFY(currentItem() != oldItem.data());
        QCOMPARE(currentItem()->property("viewModel").value<QObject *>(), replacement.get());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!oldItem);
        original.reset(); // 旧销毁连接已经断开，不能清空新页面。
        QVERIFY(currentItem());
        QCOMPARE(host->property("model").value<QObject *>(), replacement.get());
        QPointer<QQuickItem> replacedItem = currentItem();
        replacement.reset();
        QVERIFY(!host->property("model").value<QObject *>());
        QVERIFY(!currentItem());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!replacedItem);
        HomeViewModel next(std::make_shared<CounterService>(), testWindows());
        QQmlEngine::setObjectOwnership(&next, QQmlEngine::CppOwnership);
        QVERIFY(host->setProperty("model", QVariant::fromValue(&next)));
        QVERIFY(currentItem());
        QVERIFY(host->setProperty("model", QVariant::fromValue(static_cast<ViewModelBase *>(nullptr))));
        QVERIFY(!currentItem());
        QVERIFY(host->property("errorString").toString().isEmpty());
        QVERIFY(host->setProperty("model", QVariant::fromValue(&next)));
        QVERIFY(currentItem());
        host.reset();
        QCOMPARE(QQmlEngine::objectOwnership(&next), QQmlEngine::CppOwnership);
        QVERIFY(!next.isInitialized());
        QVERIFY(!next.isActive());
        QCOMPARE(warnings.count(), 0);
    }


    void conductorBindingAndViewLifetime_data()
    {
        QTest::addColumn<bool>("parentClose");
        QTest::newRow("close-current") << false;
        QTest::newRow("close-parent") << true;
    }

    void conductorBindingAndViewLifetime()
    {
        QFETCH(bool, parentClose);
        HomeConductor conductor;
        conductor.activate();
        conductor.activateItem(std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows()));
        QPointer<HomeViewModel> oldVm = conductor.activeItem();
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Caliburn.Micro.Qt 1.0
            ViewHost {
                required property ConductorSingleItem conductor
                width: 400
                height: 340
                model: conductor.activeItem
            }
        )", QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> host(component.createWithInitialProperties({
            {"conductor", QVariant::fromValue(static_cast<ConductorSingleItem *>(&conductor))}
        }));
        QVERIFY2(host, qPrintable(component.errorString()));
        const auto currentItem = [&] { return host->property("item").value<QQuickItem *>(); };
        QPointer<QQuickItem> oldView = currentItem();
        QVERIFY(oldView);
        conductor.activateItem(std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows()));
        QPointer<HomeViewModel> replacement = conductor.activeItem();
        QCOMPARE(currentItem()->property("viewModel").value<QObject *>(), replacement.data());
        QTRY_VERIFY(!oldVm && !oldView);
        QPointer<QQuickItem> replacementView = currentItem();
        if (parentClose) {
            conductor.deactivate(true);
            QVERIFY(!conductor.activeItem() && !currentItem());
            conductor.activate();
            QVERIFY(!conductor.activeItem());
        } else {
            conductor.closeItem(replacement);
            QVERIFY(!conductor.activeItem() && !currentItem());
        }
        QTRY_VERIFY(!replacement && !replacementView);
        QVERIFY(!conductor.activeItem() && !currentItem());
        QVERIFY(host->property("errorString").toString().isEmpty());
        QCOMPARE(warnings.count(), 0);
    }

    void twoHostsReleaseBeforeVm_data()
    {
        QTest::addColumn<bool>("destroyOwner");
        QTest::newRow("parent-close") << false;
        QTest::newRow("owner-destruction") << true;
    }

    void twoHostsReleaseBeforeVm()
    {
        QFETCH(bool, destroyOwner);
        auto conductor = std::make_unique<HomeConductor>();
        conductor->activate();
        conductor->activateItem(std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows()));
        QPointer<HomeViewModel> model = conductor->activeItem();
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Caliburn.Micro.Qt 1.0
            ViewHost { width: 400; height: 340 }
        )", QUrl());
        const QVariantMap properties{{"model", QVariant::fromValue(model.data())}};
        std::unique_ptr<QObject> first(component.createWithInitialProperties(properties));
        std::unique_ptr<QObject> second(component.createWithInitialProperties(properties));
        QVERIFY2(first && second, qPrintable(component.errorString()));
        QPointer<QObject> firstView = first->property("item").value<QObject *>();
        QPointer<QObject> secondView = second->property("item").value<QObject *>();
        QVERIFY(firstView && secondView);
        bool viewsGoneBeforeVm = false;
        connect(model, &QObject::destroyed, &engine, [&] {
            viewsGoneBeforeVm = !firstView && !secondView;
        });
        if (destroyOwner) conductor.reset();
        else conductor->deactivate(true);
        QVERIFY(!first->property("item").value<QObject *>());
        QVERIFY(!second->property("item").value<QObject *>());
        QTRY_VERIFY(!model && !firstView && !secondView);
        QVERIFY(viewsGoneBeforeVm);
        QCOMPARE(warnings.count(), 0);
    }

    void singleSuspensionRecreatesViewAndKeepsParent()
    {
        HomeConductor conductor;
        conductor.activate();
        conductor.activateItem(std::make_unique<HomeViewModel>(std::make_shared<CounterService>(), testWindows()));
        auto *home = conductor.activeItem();
        home->add(3);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Caliburn.Micro.Qt 1.0
            ViewHost {
                required property ConductorSingleItem conductor
                required property ScreenViewModel page
                readonly property QtObject logicalParent: page ? page.parentViewModel : null
                width: 400
                height: 340
                model: conductor.activeItem
            }
        )", QUrl());
        std::unique_ptr<QObject> host(component.createWithInitialProperties({
            {"conductor", QVariant::fromValue(static_cast<ConductorSingleItem *>(&conductor))},
            {"page", QVariant::fromValue(static_cast<ScreenViewModel *>(home))}
        }));
        QVERIFY2(host, qPrintable(component.errorString()));
        const auto item = [&] { return host->property("item").value<QQuickItem *>(); };
        QVERIFY(item());
        auto *input = item()->findChild<QQuickItem *>("focusInput");
        QVERIFY(input && input->setProperty("text", QStringLiteral("临时文本")));
        QPointer<QQuickItem> firstView = item();
        QPointer<HomeViewModel> vm = home;
        QCOMPARE(host->property("logicalParent").value<QObject *>(), &conductor);
        QVERIFY(!home->setProperty("parentViewModel", QVariant::fromValue(static_cast<QObject *>(nullptr))));
        IConductor *api = qobject_cast<IConductor *>(&conductor);
        QVERIFY(api); api->deactivateItem(home, false);
        QVERIFY(!item() && vm && !home->isActive());
        QCOMPARE(host->property("logicalParent").value<QObject *>(), &conductor);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!firstView && vm);
        api->activateItem(home);
        QVERIFY(item() && home->isActive());
        QCOMPARE(item()->property("viewModel").value<QObject *>(), home);
        QCOMPARE(home->count(), 3);
        QCOMPARE(item()->findChild<QQuickItem *>("focusInput")->property("text").toString(), QString());
        QPointer<QQuickItem> lastView = item();
        bool viewGoneBeforeVm = false;
        connect(home, &QObject::destroyed, &engine, [&] { viewGoneBeforeVm = lastView.isNull(); });
        api->deactivateItem(home, true);
        QVERIFY(!item());
        QVERIFY(!host->property("logicalParent").value<QObject *>());
        QTRY_VERIFY(!vm && !lastView);
        QVERIFY(viewGoneBeforeVm);
        QCOMPARE(warnings.count(), 0);
    }

    void hostWaitsForCompletion()
    {
        HomeViewModel home(std::make_shared<CounterService>(), testWindows());
        QQmlEngine::setObjectOwnership(&home, QQmlEngine::CppOwnership);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData("import Caliburn.Micro.Qt 1.0; ViewHost {}", QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> host(component.beginCreate(engine.rootContext()));
        QVERIFY(host);
        QVERIFY(host->setProperty("model", QVariant::fromValue(&home)));
        QVERIFY(!host->property("item").value<QObject *>());
        component.completeCreate();
        QVERIFY(host->property("item").value<QQuickItem *>());
        for (const char *property : {"item", "errorString"}) {
            const auto index = host->metaObject()->indexOfProperty(property);
            QVERIFY(index >= 0);
            QVERIFY(!host->metaObject()->property(index).isWritable());
        }
    }

    void shellLifecycleAndHomeDestruction()
    {
        auto assembled = buildShell();
        auto &shell = *assembled;
        auto *home = shell.home();
        QQmlEngine::setObjectOwnership(&shell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(home, QQmlEngine::CppOwnership);
        QQmlApplicationEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        engine.setInitialProperties({{"viewModel", QVariant::fromValue(&shell)}});
        engine.load(ViewLocator::viewUrl(&shell));
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
        QVERIFY(window);
        auto *label = window->findChild<QQuickItem *>(QStringLiteral("lifecycleLabel"));
        QVERIFY(label && homeItem(window));
        QCOMPARE(label->property("text").toString(), QStringLiteral("Shell：未初始化 / 未激活\nHome：未初始化 / 未激活\nDetail：无页面"));
        shell.activate();
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("Shell：已初始化 / 已激活\nHome：已初始化 / 已激活\nDetail：无页面"));
        home->deactivate();
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("Shell：已初始化 / 已激活\nHome：已初始化 / 未激活\nDetail：无页面"));
        QVERIFY(homeItem(window)); // 停用不触发宿主卸载。
        delete home;
        QTRY_VERIFY(!homeItem(window));
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("Shell：已初始化 / 已激活\nHome：无页面\nDetail：无页面"));
        shell.deactivate(true);
        QCOMPARE(warnings.count(), 0);
        window->close();
    }

    void shellRebuildPreservesCountAndViewLifetime()
    {
        auto shell = buildShell();
        shell->activate();
        QQmlApplicationEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        engine.setInitialProperties({{"viewModel", QVariant::fromValue(shell.get())}});
        engine.load(ViewLocator::viewUrl(shell.get()));
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().front());
        QVERIFY(window && homeItem(window));
        QPointer<HomeViewModel> oldVm = shell->home();
        QPointer<QQuickItem> oldView = homeItem(window);
        bool viewGoneBeforeVm = false;
        connect(oldVm.data(), &QObject::destroyed, this, [&] { viewGoneBeforeVm = oldView.isNull(); });
        oldVm->add(4);
        shell->deactivate();
        shell->activate();
        QCOMPARE(shell->home(), oldVm.data());
        QCOMPARE(homeItem(window), oldView.data());
        shell->deactivate(true);
        QVERIFY(!shell->home());
        QVERIFY(!shell->activeItem());
        QVERIFY(oldVm && !oldVm->isActive());
        QTRY_VERIFY(!homeItem(window));
        shell->activate();
        QTRY_VERIFY(displaysHome(window, shell->home()));
        QTRY_VERIFY(!oldVm && !oldView);
        QVERIFY(viewGoneBeforeVm);
        auto *home = shell->home();
        QCOMPARE(home->count(), 4);
        auto *label = homeItem(window)->findChild<QQuickItem *>("messageLabel");
        QVERIFY(label);
        QCOMPARE(label->property("text").toString(), QStringLiteral("已点击 4 次"));
        auto *increase = homeItem(window)->findChild<QQuickItem *>("increment");
        QVERIFY(increase && increase->isEnabled());
        const QPoint point = increase->mapToScene(QPointF(increase->width() / 2, increase->height() / 2)).toPoint();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        QTRY_COMPARE(home->count(), 5);
        QVERIFY(!increase->isEnabled());
        QCOMPARE(warnings.count(), 0);
        window->close();
    }

    void activeItemAssignmentRequiresOwnership()
    {
        Conductor<>::Collection::OneActive pages;
        pages.activateItem(std::make_unique<ViewModelBase>());
        auto *first = pages.activeItem();
        pages.activateItem(std::make_unique<ViewModelBase>());
        auto *second = pages.activeItem();
        ViewModelBase unregistered(&pages);
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQml
            import Caliburn.Micro.Qt 1.0
            QtObject {
                required property ConductorCollectionOneActiveBase pages
                property QtObject target
                onTargetChanged: pages.activeItem = target
            }
        )", QUrl());
        std::unique_ptr<QObject> observer(component.createWithInitialProperties({
            {"pages", QVariant::fromValue(static_cast<ConductorCollectionOneActiveBase *>(&pages))}
        }));
        QVERIFY2(observer, qPrintable(component.errorString()));
        QVERIFY(observer->setProperty("target", QVariant::fromValue(&unregistered)));
        QCOMPARE(pages.activeItem(), second);
        QCOMPARE(pages.items().size(), 2);
        QVERIFY(observer->setProperty("target", QVariant::fromValue(first)));
        QCOMPARE(pages.activeItem(), first);
    }

    void collectionSnapshotBinding()
    {
        Conductor<>::Collection::OneActive conductor;
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQml
            import Caliburn.Micro.Qt 1.0
            QtObject {
                required property ConductorCollectionOneActiveBase conductor
                readonly property int itemCount: conductor.items.length
                readonly property ViewModelBase first: itemCount > 0 ? conductor.items[0] : null
                readonly property ViewModelBase current: conductor.activeItem
            }
        )", QUrl());
        std::unique_ptr<QObject> observer(component.createWithInitialProperties({
            {"conductor", QVariant::fromValue(static_cast<ConductorCollectionOneActiveBase *>(&conductor))}
        }));
        QVERIFY2(observer, qPrintable(component.errorString()));
        const auto property = conductor.metaObject()->property(conductor.metaObject()->indexOfProperty("items"));
        QVERIFY(!property.isWritable());
        QCOMPARE(observer->property("itemCount").toInt(), 0);
        conductor.activateItem(std::make_unique<ViewModelBase>());
        auto *first = conductor.activeItem();
        QCOMPARE(observer->property("first").value<QObject *>(), first);
        conductor.activateItem(std::make_unique<ViewModelBase>());
        QCOMPARE(observer->property("itemCount").toInt(), 2);
        QCOMPARE(observer->property("first").value<QObject *>(), first);
        QCOMPARE(observer->property("current").value<QObject *>(), conductor.activeItem());
        conductor.closeItem(conductor.activeItem());
        QCOMPARE(observer->property("itemCount").toInt(), 1);
        QCOMPARE(observer->property("current").value<QObject *>(), first);
        delete first;
        QCOMPARE(observer->property("itemCount").toInt(), 0);
        QVERIFY(!observer->property("current").value<QObject *>());
    }

    void collectionNavigationRecreatesViews()
    {
        auto windows = std::make_shared<WindowManager>();
        auto root = buildShell(windows);
        QPointer<ShellViewModel> shell = root.get();
        shell->activate();
        auto *home = shell->home();
        home->add(3);
        QCOMPARE(home->parentViewModel(), shell.get());
        WindowCleanup cleanup{*windows};
        auto *window = showManagedWindow(*windows, std::move(root));
        QVERIFY(window);
        auto &engine = *qmlEngine(window);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        // 窗口显示不代表已激活；无头平台需要处理激活事件后才能验证键盘焦点。
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(displaysHome(window, home));
        QPointer<QQuickItem> firstHomeView = homeItem(window);
        auto *input = firstHomeView->findChild<QQuickItem *>(QStringLiteral("focusInput"));
        QVERIFY(input);
        QVERIFY(input->setProperty("text", QStringLiteral("临时文本")));
        auto *show = window->findChild<QQuickItem *>(QStringLiteral("showDetail"));
        QVERIFY(show && show->isEnabled());
        QVERIFY(!window->findChild<QQuickItem *>(QStringLiteral("goHome")));
        QVERIFY(!window->findChild<QQuickItem *>(QStringLiteral("goBack")));
        QVERIFY(window->isVisible()); // 根窗口关闭行为由独立守卫测试覆盖。
        const auto click = [window](QQuickItem *button) {
            QTest::mouseClick(button->window(), Qt::LeftButton, Qt::NoModifier,
                              button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        };
        // 显式模拟导航按钮已获焦点，避免依赖平台是否默认让鼠标点击聚焦按钮。
        show->forceActiveFocus(Qt::TabFocusReason);
        QTRY_VERIFY(show->hasActiveFocus());
        click(show);
        auto *detail = shell->detail();
        QVERIFY(detail && shell->home() == home && !home->isActive());
        QCOMPARE(home->parentViewModel(), shell.get());
        QCOMPARE(detail->parentViewModel(), shell.get());
        QTRY_VERIFY(homeItem(window)
                    && homeItem(window)->property("viewModel").value<QObject *>() == detail);
        QTRY_VERIFY(!firstHomeView);
        QPointer<QQuickItem> firstDetailView = homeItem(window);
        QTRY_VERIFY(firstDetailView && firstDetailView->hasActiveFocus());
        auto *label = firstDetailView->findChild<QQuickItem *>(QStringLiteral("detailMessageLabel"));
        QVERIFY(label);
        QCOMPARE(label->property("text").toString(), QStringLiteral("共享计数：3"));
        QPointer<QQuickItem> back = firstDetailView->findChild<QQuickItem *>(QStringLiteral("goBack"));
        QVERIFY(back && !show->isEnabled() && back->isEnabled());
        QPointer<DetailViewModel> oldDetail = detail;
        QStringList destruction;
        connect(firstDetailView.data(), &QObject::destroyed, &engine, [&] { destruction << "view"; });
        connect(detail, &QObject::destroyed, &engine, [&] { destruction << "vm"; });
        click(back.data());
        QTRY_VERIFY(windows->busy());
        QCOMPARE(shell->activeItem(), detail);
        auto *accept = dialogControl(window, "dialogAccept");
        QVERIFY(accept); click(accept);
        QTRY_VERIFY(displaysHome(window, home));
        QTRY_VERIFY(!firstDetailView && !oldDetail && !back);
        QCOMPARE(destruction, QStringList({"view", "vm"}));
        QVERIFY(shell->home() == home && home->isActive());
        QCOMPARE(home->count(), 3);
        auto *secondHomeView = homeItem(window);
        input = secondHomeView->findChild<QQuickItem *>(QStringLiteral("focusInput"));
        QVERIFY(input);
        QCOMPARE(input->property("text").toString(), QString());
        auto *scope = secondHomeView->findChild<QQuickItem *>(QStringLiteral("inputScope"));
        QTRY_VERIFY(scope && scope->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_2);
        QTRY_COMPARE(home->count(), 5);
        click(show);
        QTRY_VERIFY(shell->detail() && homeItem(window)
                    && homeItem(window)->property("viewModel").value<QObject *>() == shell->detail());
        label = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("detailMessageLabel"));
        QCOMPARE(label->property("text").toString(), QStringLiteral("共享计数：5"));
        back = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("goBack"));
        QVERIFY(back && back->isEnabled());
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(back->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(windows->busy());
        auto *confirm = dialogControl(window, "dialogAccept");
        QVERIFY(confirm); confirm->forceActiveFocus();
        QTest::keyClick(dialogWindow(window), Qt::Key_Return);
        QTRY_VERIFY(displaysHome(window, home));
        QTRY_VERIFY(!back);
        QCOMPARE(home->count(), 5);
        click(show);
        QTRY_VERIFY(shell->detail());
        QCOMPARE(warnings.count(), 0);
        shell->deactivate(true);
        QVERIFY(shell->items().isEmpty());
        QVERIFY(!shell->activeItem());
        QTRY_VERIFY(!homeItem(window));
        window->close();
    }

    void detailReturnButtonHandlesFactoryFailure()
    {
        auto service = std::make_shared<CounterService>();
        bool fail = false;
        auto shell = std::make_unique<ShellViewModel>([&] {
            if (fail) throw std::runtime_error("Home 工厂失败");
            return std::make_unique<HomeViewModel>(service, testWindows());
        }, [service] { return std::make_unique<DetailViewModel>(service, testWindows()); });
        shell->activate();
        shell->home()->add(2);
        QQmlApplicationEngine engine;
        useEmbeddedModules(engine);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        engine.setInitialProperties({{"viewModel", QVariant::fromValue(shell.get())}});
        engine.load(ViewLocator::viewUrl(shell.get()));
        QVERIFY(engine.rootObjects().size() == 1);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window && QTest::qWaitForWindowExposed(window));
        shell->showDetail();
        auto *detail = shell->detail();
        QTRY_VERIFY(homeItem(window) && homeItem(window)->property("viewModel").value<QObject *>() == detail);
        QPointer<QQuickItem> view = homeItem(window);
        QPointer<QQuickItem> back = view->findChild<QQuickItem *>(QStringLiteral("goBack"));
        QVERIFY(back);
        delete shell->home();
        fail = true;
        const auto click = [&] {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                back->mapToScene(QPointF(back->width() / 2, back->height() / 2)).toPoint());
        };
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Detail: navigation back failed:.*Home 工厂失败"));
        click();
        QCOMPARE(shell->activeItem(), detail);
        QCOMPARE(detail->parentViewModel(), shell.get());
        QVERIFY(detail->isActive() && back && back->isEnabled());
        QCOMPARE(homeItem(window), view.data());
        QCOMPARE(detail->count(), 2);
        fail = false;
        click();
        QTRY_VERIFY(displaysHome(window, shell->home()));
        QTRY_VERIFY(!back && !view);
        QCOMPARE(shell->home()->count(), 2);
        QCOMPARE(warnings.count(), 0);
        window->close();
    }

    void hostFailurePaths()
    {
        HomeViewModel home(std::make_shared<CounterService>(), testWindows());
        ShellViewModel shell(makeHomeFactory(), makeDetailFactory());
        UnknownVm unknown;
        MissingResourceVm missing;
        WrongTypeVm wrong;
        MissingPropertyVm noProperty;
        MissingRequiredVm required;
        NonVisualVm nonVisual;
        SyntaxVm syntax;
        MismatchVm mismatch;
        QQmlEngine engine;
        useEmbeddedModules(engine);
        QQmlComponent component(&engine);
        component.setData("import QtQuick; import Caliburn.Micro.Qt 1.0; ViewHost { width: 400; height: 340 }", QUrl());
        std::unique_ptr<QObject> host(component.create());
        QVERIFY2(host, qPrintable(component.errorString()));
        QQmlEngine::setObjectOwnership(&home, QQmlEngine::CppOwnership);
        for (auto *vm : std::initializer_list<ViewModelBase *>{&unknown, &missing, &wrong, &noProperty,
                                                             &required, &nonVisual, &syntax, &mismatch, &shell}) {
            QQmlEngine::setObjectOwnership(vm, QQmlEngine::CppOwnership);
            QVERIFY(host->setProperty("model", QVariant::fromValue(&home)));
            QVERIFY(host->property("item").value<QQuickItem *>());
            QPointer<QQuickItem> oldItem = host->property("item").value<QQuickItem *>();
            QVERIFY(host->setProperty("model", QVariant::fromValue(vm)));
            QVERIFY(!host->property("item").value<QQuickItem *>());
            QVERIFY(!host->property("errorString").toString().isEmpty());
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(!oldItem);
        }
        QVERIFY(host->setProperty("model", QVariant::fromValue(&home)));
        QVERIFY(host->property("item").value<QQuickItem *>());
        QVERIFY(host->property("errorString").toString().isEmpty());
        QVERIFY(host->setProperty("model", QVariant::fromValue(static_cast<ViewModelBase *>(nullptr))));
        QVERIFY(!host->property("item").value<QQuickItem *>());
        QVERIFY(host->property("errorString").toString().isEmpty());
    }

    void shellButtonClicks()
    {
        auto windows = std::make_shared<WindowManager>();
        auto root = buildShell(windows);
        QPointer<ShellViewModel> shell = root.get();
        auto *vm = shell->home();
        shell->initialize();
        shell->activate();
        QPointer<HomeViewModel> weak = vm;
        {
            QVERIFY(QFile::exists(QStringLiteral(":/qt/qml/CaliburnExample/views/ShellView.qml")));
            WindowCleanup cleanup{*windows};
            auto *window = showManagedWindow(*windows, std::move(root));
            QVERIFY(window);
            auto &engine = *qmlEngine(window);
            QSignalSpy warnings(&engine, &QQmlEngine::warnings);
            QCOMPARE(window->property("viewModel").value<QObject *>(), shell.get());
            auto *label = window->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
            auto *increase = window->findChild<QQuickItem *>(QStringLiteral("increment"));
            auto *reset = window->findChild<QQuickItem *>(QStringLiteral("reset"));
            QVERIFY(label && increase && reset);
            QVERIFY(QTest::qWaitForWindowExposed(window));
            QCOMPARE(label->property("text").toString(), QStringLiteral("已点击 0 次"));
            QCOMPARE(increase->property("text").toString(), vm->incrementText());
            QTRY_VERIFY(increase->isEnabled());
            QTRY_VERIFY(!reset->isEnabled());
            const auto click = [window](QQuickItem *item) {
                const QPoint position = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
                QTest::mouseClick(item->window(), Qt::LeftButton, Qt::NoModifier, position);
            };
            for (int i = 1; i <= 5; ++i) {
                click(increase);
                QTRY_COMPARE(vm->count(), i);
                QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 %1 次").arg(i));
            }
            QVERIFY(!increase->isEnabled());
            click(increase);
            QCOMPARE(vm->count(), 5);
            QVERIFY(reset->isEnabled());
            click(reset);
            QTRY_VERIFY(windows->currentDialog());
            auto *accept = dialogControl(window, QStringLiteral("dialogAccept"));
            QVERIFY(accept);
            click(accept);
            QTRY_COMPARE(vm->count(), 0);
            QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 0 次"));
            QTRY_VERIFY(increase->isEnabled());
            QTRY_VERIFY(!reset->isEnabled());
            engine.collectGarbage();
            QVERIFY(weak);
            QCOMPARE(warnings.count(), 0);
            window->close();
        }
        QVERIFY(!shell);
        QVERIFY(!weak);
    }

    void shellBindingsFollowReplacement()
    {
        auto windows = std::make_shared<WindowManager>();
        auto originalTree = buildShell(windows);
        auto replacementTree = buildShell(windows);
        auto &shell = *originalTree;
        auto &replacementShell = *replacementTree;
        shell.activate();
        replacementShell.activate();
        auto &original = *shell.home();
        auto &replacement = *replacementShell.home();
        QQmlEngine::setObjectOwnership(&shell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&replacementShell, QQmlEngine::CppOwnership);
        for (auto *vm : {&original, &replacement})
            QQmlEngine::setObjectOwnership(vm, QQmlEngine::CppOwnership);
        for (int i = 0; i < 5; ++i)
            replacement.increment();

        WindowCleanup cleanup{*windows};
        auto *window = showManagedWindow(*windows, std::move(originalTree));
        QVERIFY(window);
        auto &engine = *qmlEngine(window);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        auto *label = window->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        auto *increase = window->findChild<QQuickItem *>(QStringLiteral("increment"));
        auto *reset = window->findChild<QQuickItem *>(QStringLiteral("reset"));
        QVERIFY(label && increase && reset);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(increase->isEnabled());
        QVERIFY(!reset->isEnabled());
        // 仅替换 View 绑定；两个 VM 共用同一窗口服务，不切换窗口关联。
        QVERIFY(window->setProperty("viewModel", QVariant::fromValue(&replacementShell)));
        QTRY_VERIFY(displaysHome(window, &replacement));
        label = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        increase = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("increment"));
        reset = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("reset"));
        QVERIFY(label && increase && reset);
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 5 次"));
        QTRY_VERIFY(!increase->isEnabled());
        QTRY_VERIFY(reset->isEnabled());

        // 旧 VM 的通知不能再影响 View，新 VM 的方法仍由真实按钮事件调用。
        original.increment();
        QCOMPARE(label->property("text").toString(), QStringLiteral("已点击 5 次"));
        QVERIFY(!increase->isEnabled());
        const auto click = [window](QQuickItem *item) {
            const QPoint position = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
            QTest::mouseClick(item->window(), Qt::LeftButton, Qt::NoModifier, position);
        };
        click(reset);
        QTRY_VERIFY(windows->currentDialog());
        auto *accept = dialogControl(window, QStringLiteral("dialogAccept"));
        QVERIFY(accept);
        click(accept);
        QTRY_COMPARE(replacement.count(), 0);
        QCOMPARE(original.count(), 1);
        QTRY_VERIFY(increase->isEnabled());
        QTRY_VERIFY(!reset->isEnabled());
        QSignalSpy count(&replacement, &HomeViewModel::countChanged);
        click(increase);
        QTRY_COMPARE(replacement.count(), 1);
        QCOMPARE(count.count(), 1);
        QCOMPARE(original.count(), 1);
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 1 次"));
        QCOMPARE(warnings.count(), 0);
        window->close();
    }

    void shellParameterButton()
    {
        auto windows = std::make_shared<WindowManager>();
        auto originalTree = buildShell(windows);
        auto replacementTree = buildShell(windows);
        auto &shell = *originalTree;
        auto &replacementShell = *replacementTree;
        shell.activate();
        replacementShell.activate();
        auto &original = *shell.home();
        auto &replacement = *replacementShell.home();
        QQmlEngine::setObjectOwnership(&shell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&replacementShell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&original, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&replacement, QQmlEngine::CppOwnership);
        WindowCleanup cleanup{*windows};
        auto *window = showManagedWindow(*windows, std::move(originalTree));
        QVERIFY(window);
        auto &engine = *qmlEngine(window);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        auto *button = window->findChild<QQuickItem *>(QStringLiteral("addTwo"));
        auto *label = window->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        QVERIFY(button && label);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto click = [window, &button] {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                             button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        };
        QSignalSpy originalCount(&original, &HomeViewModel::countChanged);
        QVERIFY(button->isEnabled());
        click();
        QTRY_COMPARE(original.count(), 2);
        QCOMPARE(originalCount.count(), 1);
        click();
        QTRY_COMPARE(original.count(), 4);
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 4 次"));
        QVERIFY(!button->isEnabled());
        click();
        QCOMPARE(original.count(), 4);
        QCOMPARE(originalCount.count(), 2);

        QVERIFY(window->setProperty("viewModel", QVariant::fromValue(&replacementShell)));
        QTRY_VERIFY(displaysHome(window, &replacement));
        button = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("addTwo"));
        label = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        QVERIFY(button && label);
        QTRY_VERIFY(button->isEnabled());
        original.increment();
        QVERIFY(button->isEnabled());
        QSignalSpy replacementCount(&replacement, &HomeViewModel::countChanged);
        click();
        QTRY_COMPARE(replacement.count(), 2);
        QCOMPARE(replacementCount.count(), 1);
        QCOMPARE(original.count(), 5);
        replacement.increment();
        QVERIFY(button->isEnabled()); // 3 + 2 恰好到上限。
        click();
        QTRY_COMPARE(replacement.count(), 5);
        QVERIFY(!button->isEnabled());
        replacement.reset();
        acceptDialog(window);
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(warnings.count(), 0);
        window->close();
    }

    void shellKeyboardAndFocus()
    {
        auto windows = std::make_shared<WindowManager>();
        auto originalTree = buildShell(windows);
        auto replacementTree = buildShell(windows);
        auto &shell = *originalTree;
        auto &replacementShell = *replacementTree;
        shell.activate();
        replacementShell.activate();
        auto &original = *shell.home();
        auto &replacement = *replacementShell.home();
        QQmlEngine::setObjectOwnership(&shell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&replacementShell, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&original, QQmlEngine::CppOwnership);
        QQmlEngine::setObjectOwnership(&replacement, QQmlEngine::CppOwnership);
        WindowCleanup cleanup{*windows};
        auto *window = showManagedWindow(*windows, std::move(originalTree));
        QVERIFY(window);
        auto &engine = *qmlEngine(window);
        QSignalSpy warnings(&engine, &QQmlEngine::warnings);
        auto *page = window->findChild<QQuickItem *>(QStringLiteral("inputScope"));
        auto *input = window->findChild<QQuickItem *>(QStringLiteral("focusInput"));
        auto *increase = window->findChild<QQuickItem *>(QStringLiteral("increment"));
        auto *label = window->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        auto *addTwo = window->findChild<QQuickItem *>(QStringLiteral("addTwo"));
        auto *reset = window->findChild<QQuickItem *>(QStringLiteral("reset"));
        QVERIFY(page && input && increase && label && addTwo && reset);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_COMPARE(window->activeFocusItem(), page);
        const auto press = [window](int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                                    bool repeat = false) {
            QKeyEvent event(QEvent::KeyPress, key, modifiers, QString::number(2), repeat);
            QCoreApplication::sendEvent(window, &event);
            const bool accepted = event.isAccepted();
            QKeyEvent release(QEvent::KeyRelease, key, modifiers, QString::number(2), repeat);
            QCoreApplication::sendEvent(window, &release);
            return accepted;
        };
        QSignalSpy count(&original, &HomeViewModel::countChanged);
        QVERIFY(!press(Qt::Key_2, Qt::NoModifier, true));
        QVERIFY(!press(Qt::Key_2, Qt::ControlModifier));
        QVERIFY(!press(Qt::Key_2, Qt::ShiftModifier));
        QVERIFY(!press(Qt::Key_3));
        QCOMPARE(original.count(), 0);
        QVERIFY(press(Qt::Key_2));
        QCOMPARE(original.count(), 2);
        QCOMPARE(count.count(), 1);
        QVERIFY(!press(Qt::Key_2, Qt::NoModifier, true));
        QCOMPARE(original.count(), 2);
        QVERIFY(press(Qt::Key_2));
        QCOMPARE(original.count(), 4);
        QVERIFY(!press(Qt::Key_2));
        QCOMPARE(original.count(), 4);
        QCOMPARE(count.count(), 2);

        original.reset();
        acceptDialog(window);
        const auto click = [window](QQuickItem *item) {
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                             item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
        };
        click(input);
        QTRY_VERIFY(input->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(input->property("text").toString(), QStringLiteral("2"));
        QCOMPARE(original.count(), 0);
        QTest::keyClick(window, Qt::Key_Backspace);
        QCOMPARE(input->property("text").toString(), QString());
        QCOMPARE(original.count(), 0);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, page->mapToScene(QPointF(8, 8)).toPoint());
        QTRY_COMPARE(window->activeFocusItem(), page);
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(increase->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(original.count(), 1); // 按钮原生空格操作继续可用。
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(original.count(), 3); // 按钮未消费的 2 向页面传播。
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(addTwo->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(reset->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(input->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Backtab);
        QTRY_VERIFY(reset->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_Backtab);
        QTRY_VERIFY(addTwo->hasActiveFocus());
        original.increment(); // 加 2 禁用，Tab 应跳过它。
        increase->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Tab);
        QTRY_VERIFY(reset->hasActiveFocus());
        increase->forceActiveFocus();

        QVERIFY(window->setProperty("viewModel", QVariant::fromValue(&replacementShell)));
        QTRY_VERIFY(displaysHome(window, &replacement));
        page = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("inputScope"));
        label = homeItem(window)->findChild<QQuickItem *>(QStringLiteral("messageLabel"));
        QVERIFY(page && label);
        QTRY_COMPARE(window->activeFocusItem(), page);
        QSignalSpy replacementCount(&replacement, &HomeViewModel::countChanged);
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(replacement.count(), 2);
        QCOMPARE(replacementCount.count(), 1);
        QCOMPARE(original.count(), 4);
        original.increment();
        QTRY_COMPARE(label->property("text").toString(), QStringLiteral("已点击 2 次"));
        QCOMPARE(warnings.count(), 0);
        window->close();
    }
};

QTEST_MAIN(QmlTests)
#include "tst_qml.moc"
