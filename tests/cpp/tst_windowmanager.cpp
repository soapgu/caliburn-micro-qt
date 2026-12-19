#include <CaliburnMicroQt/WindowManager.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <CaliburnMicroQt/Conductor.h>
#include <HomeViewModel.h>
#include <DetailViewModel.h>
#include <CaliburnMicroQt/ConfirmActionViewModel.h>
#include "../support/TestWindowManager.h"
#include "../support/DialogWindowSupport.h"
#include "ViewModelLifetime.h"
#include <QQmlEngine>
#include <QQmlComponent>
#include <QQmlExtensionPlugin>
#include <QQuickStyle>
#include <QtTest>
#include <QThread>
#include <stdexcept>

Q_IMPORT_QML_PLUGIN(CaliburnMicroQtPlugin)

class DialogProbe : public ScreenViewModel
{
    Q_OBJECT
public:
    QStringList *events = nullptr;
    bool failActivate = false;
    bool failClose = false;
    bool failGuard = false;
    bool deferred = false;
    bool allowed = true;
    int checks = 0;
    int *checkCounter = nullptr;
    CloseCallback pending;
    std::function<void()> activationAction;
    std::function<void()> guardAction;
    void canClose(CloseCallback callback) override {
        ++checks;
        if (checkCounter) ++*checkCounter;
        if (guardAction) guardAction();
        if (failGuard) throw std::runtime_error("守卫失败");
        if (deferred) pending = std::move(callback);
        else callback(allowed);
    }
    void decide(bool value) { auto callback = std::move(pending); callback(value); }
protected:
    void onActivate() override {
        if (events) *events << "activate";
        if (activationAction) activationAction();
        if (failActivate) throw std::runtime_error("激活失败");
    }
    void onDeactivate(bool close) override {
        if (events) *events << (close ? "close" : "deactivate");
        if (failClose) throw std::runtime_error("关闭失败");
    }
};
class WindowProbe : public DialogProbe { Q_OBJECT };
class MissingWindowProbe : public DialogProbe { Q_OBJECT };
class NonWindowProbe : public DialogProbe { Q_OBJECT };
class RemoteWindowProbe : public DialogProbe { Q_OBJECT };
class UnmappedWindowProbe : public DialogProbe { Q_OBJECT };
class UnmappedDialog : public ScreenViewModel { Q_OBJECT };

// 模拟旧应用只实现 IWindowManager 的服务，不继承默认 WindowManager。
class LegacyWindowManager : public IWindowManager
{
public:
    bool showWindowCore(std::unique_ptr<QObject>, const QVariant &, const WindowOptions &,
                    const std::optional<QString> &) override { return false; }
    QQuickWindow *windowFor(QObject *) const override { return nullptr; }
    bool busy() const override { return false; }
    QObject *currentDialog() const override { return nullptr; }
    QFuture<DialogResult> showDialogAsync(std::unique_ptr<QObject>, QObject *,
            const DialogOptions &, const std::optional<QString> &) override
    {
        QPromise<DialogResult> promise;
        promise.start();
        auto future = promise.future();
        promise.addResult(DialogResult{});
        promise.finish();
        return future;
    }
};

static QQuickWindow *ordinaryWindow(ScreenViewModel *vm)
{
    for (auto *window : QGuiApplication::allWindows()) {
        if (window->property("viewModel").value<ScreenViewModel *>() == vm)
            return qobject_cast<QQuickWindow *>(window);
    }
    return nullptr;
}

class WindowManagerTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Basic");
        QVERIFY(ViewLocator::registerView<DialogProbe>(QUrl("qrc:/tests/fixtures/Probe.qml")));
        QVERIFY(ViewLocator::registerView<ScreenViewModel>(QUrl("qrc:/tests/fixtures/Probe.qml")));
        QVERIFY(ViewLocator::registerView<WindowProbe>(QUrl("qrc:/tests/fixtures/WindowProbe.qml")));
        QVERIFY(ViewLocator::registerView<MissingWindowProbe>(QUrl("qrc:/tests/missing-window.qml")));
        QVERIFY(ViewLocator::registerView<NonWindowProbe>(QUrl("qrc:/tests/fixtures/NonVisual.qml")));
        QVERIFY(ViewLocator::registerView<RemoteWindowProbe>(QUrl("https://example.invalid/Window.qml")));
        QVERIFY(ViewLocator::freeze());
    }
    void lifecycleCapabilityAndLegacyService() {
        WindowManager manager;
        IWindowManager *service = &manager;
        auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(service);
        QVERIFY(lifecycle);
        QCOMPARE(lifecycle, static_cast<IWindowManagerLifecycle *>(&manager));
        LegacyWindowManager legacy;
        service = &legacy;
        QVERIFY(!qobject_cast<IWindowManagerLifecycle *>(service));
        QVERIFY(!service->busy() && !service->currentDialog());
        QVERIFY(!service->showWindow(std::make_unique<WindowProbe>()));
        auto result = service->showDialogAsync(std::make_unique<QObject>(), nullptr);
        QVERIFY(result.isFinished());
        QCOMPARE(result.result(), DialogResult{});
    }
    void lifecyclePreparationAndRelease() {
        QStringList destroyed;
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto auxiliaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> auxiliary = auxiliaryOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(static_cast<IWindowManager *>(&manager));
        QVERIFY(lifecycle);
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(manager.showWindow(std::move(auxiliaryOwner), options));
        QPointer<QQuickWindow> root = manager.windowFor(primary.data());
        QPointer<QQuickWindow> extra = manager.windowFor(auxiliary.data());
        connect(extra, &QObject::destroyed, &manager, [&] { destroyed << "aux.view"; });
        connect(auxiliary, &QObject::destroyed, &manager, [&] { destroyed << "aux.vm"; });
        connect(root, &QObject::destroyed, &manager, [&] { destroyed << "main.view"; });
        connect(primary, &QObject::destroyed, &manager, [&] { destroyed << "main.vm"; });
        QSignalSpy rootCloses(primary.data(), &ScreenViewModel::attemptingDeactivation);
        QSignalSpy extraCloses(auxiliary.data(), &ScreenViewModel::attemptingDeactivation);
        auto future = manager.showDialogAsync(std::make_unique<DialogProbe>(), primary.data());
        QPointer<QObject> dialog = manager.currentDialog();
        QPointer<QQuickWindow> modal = dialogWindow(root);
        QVERIFY(dialog && modal && manager.busy());
        lifecycle->prepareForShutdown();
        QVERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
        QVERIFY(!modal && !manager.busy() && !manager.currentDialog());
        QTRY_VERIFY(!dialog); // VM 按既有 finish() 逻辑延迟回收，窗口同步释放。
        QVERIFY(root && extra && primary && auxiliary);
        QCOMPARE(rootCloses.count(), 1);
        QVERIFY(!primary->isActive() && auxiliary->isActive());
        QCOMPARE(extraCloses.count(), 0);
        lifecycle->prepareForShutdown();
        lifecycle->releaseWindows();
        QVERIFY(!root && !extra && !primary && !auxiliary);
        QCOMPARE(destroyed, QStringList({"aux.view", "aux.vm", "main.view", "main.vm"}));
        QCOMPARE(rootCloses.count(), 1);
        QCOMPARE(extraCloses.count(), 1);
        lifecycle->prepareForShutdown();
        lifecycle->releaseWindows();
        QCOMPARE(rootCloses.count(), 1);
        QCOMPARE(extraCloses.count(), 1);
    }
    void lifecycleFailureSubscriptions() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto failingOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> failing = failingOwner.get();
        auto healthyOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> healthy = healthyOwner.get();
        failing->failClose = true;
        WindowManager manager;
        WindowCleanup cleanup{manager};
        auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(static_cast<IWindowManager *>(&manager));
        QVERIFY(lifecycle);
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(manager.showWindow(std::move(failingOwner), options));
        QVERIFY(manager.showWindow(std::move(healthyOwner), options));
        QPointer<QQuickWindow> root = manager.windowFor(primary.data());
        QPointer<QQuickWindow> broken = manager.windowFor(failing.data());
        QPointer<QQuickWindow> other = manager.windowFor(healthy.data());
        QSignalSpy failed(&manager, &WindowManager::windowCleanupFailed);
        QSignalSpy attempted(failing.data(), &ScreenViewModel::attemptingDeactivation);
        int calls = 0, disconnectedCalls = 0, destroyedContextCalls = 0;
        const auto active = lifecycle->subscribeWindowCleanupFailed(this, [&] { ++calls; });
        QVERIFY(active);
        const auto disconnected = lifecycle->subscribeWindowCleanupFailed(this, [&] { ++disconnectedCalls; });
        QVERIFY(disconnected);
        QVERIFY(QObject::disconnect(disconnected));
        auto context = std::make_unique<QObject>();
        QVERIFY(lifecycle->subscribeWindowCleanupFailed(context.get(), [&] { ++destroyedContextCalls; }));
        context.reset();
        lifecycle->releaseWindows();
        QCOMPARE(calls, 1); // DirectConnection：无需处理事件即可收到。
        QCOMPARE(failed.count(), 1);
        QCOMPARE(attempted.count(), 1);
        QCOMPARE(disconnectedCalls, 0);
        QCOMPARE(destroyedContextCalls, 0);
        QVERIFY(!root && !broken && !other);
        QVERIFY(!primary && !healthy && !failing);
        lifecycle->prepareForShutdown();
        lifecycle->releaseWindows();
        QCOMPARE(calls, 1);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(attempted.count(), 1);
    }
    void lifecycleInvalidSubscriptionsAndServiceDestruction() {
        auto manager = std::make_unique<WindowManager>();
        auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(static_cast<IWindowManager *>(manager.get()));
        QVERIFY(lifecycle);
        QVERIFY(!lifecycle->subscribeWindowCleanupFailed(nullptr, [] {}));
        QVERIFY(!lifecycle->subscribeWindowCleanupFailed(this, {}));
        QThread worker;
        auto *foreign = new QObject;
        foreign->moveToThread(&worker);
        connect(&worker, &QThread::finished, foreign, &QObject::deleteLater);
        worker.start();
        const auto invalid = lifecycle->subscribeWindowCleanupFailed(foreign, [] {});
        worker.quit();
        worker.wait();
        QVERIFY(!invalid);
        int calls = 0;
        const auto connection = lifecycle->subscribeWindowCleanupFailed(this, [&] { ++calls; });
        QVERIFY(connection);
        manager.reset();
        QVERIFY(!connection);
        QVERIFY(!QObject::disconnect(connection));
        QCoreApplication::processEvents();
        QCOMPARE(calls, 0);
    }
    // 普通窗口独立于 Bootstrapper；接管 VM、执行守卫并负责正常关闭生命周期。
    void normalWindowWithoutBootstrapper() {
        WindowManager manager;
        IWindowManager &service = manager;
        auto vmOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> vm = vmOwner.get();
        vm->deferred = true;
        QSignalSpy deactivated(vm.data(), &ScreenViewModel::deactivated);
        QVERIFY(service.showWindow(std::move(vmOwner)));
        QVERIFY(vm->isActive());
        QVERIFY(!ViewModelLifetime::find(vm.data()));
        QVERIFY(!manager.busy() && !manager.currentDialog());
        QPointer<QQuickWindow> window = ordinaryWindow(vm.data());
        QVERIFY(window && window->isVisible());
        QObject requester;
        auto dialog = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        QVERIFY(manager.busy() && dialogWindow(window));
        qobject_cast<ScreenViewModel *>(manager.currentDialog())->tryClose();
        QTRY_VERIFY(dialog.isFinished());
        QCOMPARE(dialog.result(), DialogResult{});
        vm->tryClose(true); // 普通窗口忽略结果，仍询问守卫。
        QTRY_COMPARE(vm->checks, 1);
        vm->decide(false);
        QVERIFY(window->isVisible() && vm->isActive());
        QCOMPARE(deactivated.count(), 0);
        vm->tryClose(false);
        QTRY_COMPARE(vm->checks, 2);
        vm->decide(true);
        QTRY_VERIFY(!window->isVisible());
        QCOMPARE(deactivated.count(), 1);
        QVERIFY(!vm->isActive());
        manager.releaseWindows();
        QVERIFY(!window);
        QVERIFY(!vm);
    }
    void activationSeesBoundHiddenViewAndCanOpenDialog() {
        auto vmOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> vm = vmOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        QFuture<DialogResult> future;
        vm->activationAction = [&] {
            auto *window = ordinaryWindow(vm.data());
            QVERIFY(window);
            QVERIFY(!window->isVisible());
            QVERIFY(window->handle());
            QVERIFY(!window->property("initializedAtCreation").toBool());
            QVERIFY(!window->property("activeAtCreation").toBool());
            future = manager.showDialogAsync(std::make_unique<DialogProbe>(), vm.data());
            QVERIFY(manager.busy() && manager.currentDialog());
            QVERIFY(dialogWindow(window));
        };
        QVERIFY(manager.showWindow(std::move(vmOwner)));
        QVERIFY(ordinaryWindow(vm.data())->isVisible());
        auto *dialog = qobject_cast<ScreenViewModel *>(manager.currentDialog());
        QVERIFY(dialog);
        dialog->tryClose(true);
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult(true));
    }

    void ordinaryCloseDuringActivation() {
        auto vmOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> vm = vmOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        vm->activationAction = [&] { vm->tryClose(true); };
        QSignalSpy closed(vm.data(), &ScreenViewModel::deactivated);
        QVERIFY(manager.showWindow(std::move(vmOwner)));
        QPointer<QQuickWindow> window = ordinaryWindow(vm.data());
        QVERIFY(window);
        QTRY_VERIFY(!window->isVisible());
        QCOMPARE(vm->checks, 1);
        QCOMPARE(closed.count(), 1);
    }

    void normalWindowRejectsWithoutActivating() {
        WindowManager manager;
        WindowCleanup cleanup{manager};
        QVERIFY(!manager.showWindow(std::unique_ptr<WindowProbe>{}));
        QObject parent;
        auto child = std::make_unique<WindowProbe>();
        child->setParent(&parent);
        QVERIFY(!manager.showWindow(std::move(child)));
        QVERIFY(parent.children().isEmpty());
        auto vm = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> guard = vm.get();
        QVERIFY(manager.showWindow(std::move(vm)));
        auto second = std::make_unique<WindowProbe>();
        QSignalSpy initialized(second.get(), &ScreenViewModel::isInitializedChanged);
        QPointer<WindowProbe> rejected = second.get();
        QVERIFY(!manager.showWindow(std::move(second)));
        QVERIFY(!rejected && guard && guard->isActive());
        QCOMPARE(initialized.count(), 0);
    }

    void releaseBreaksWindowServiceCycle() {
        std::weak_ptr<WindowManager> service;
        QPointer<WindowProbe> root;
        {
            auto manager = std::make_shared<WindowManager>();
            WindowCleanup cleanup{*manager};
            service = manager;
            auto model = std::make_unique<WindowProbe>();
            root = model.get();
            // 模拟业务模型持有注入的共享窗口服务。
            model->activationAction = [manager] { QVERIFY(!manager->busy()); };
            QVERIFY(manager->showWindow(std::move(model)));
            QVERIFY(root && manager->windowFor(root));
        }
        QVERIFY(!root && service.expired());
    }

    void auxiliaryCloseKeepsPrimaryAndOtherWindows() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto firstOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> first = firstOwner.get();
        auto secondOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> second = secondOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        options.geometry = QRect(70, 80, 360, 240);
        options.flags = Qt::Window | Qt::FramelessWindowHint;
        first->activationAction = [&] {
            auto *window = manager.windowFor(first.data());
            QVERIFY(window && window->handle());
            QVERIFY(!window->isVisible());
            QCOMPARE(window->geometry(), *options.geometry);
            QVERIFY(window->flags().testFlag(Qt::FramelessWindowHint));
            QVERIFY(!window->parent() && !window->transientParent());
            QCOMPARE(window->modality(), Qt::NonModal);
        };
        QVERIFY(manager.showWindow(std::move(firstOwner), options));
        QVERIFY(manager.showWindow(std::move(secondOwner), options));
        QSignalSpy primaryClosed(&manager, &IWindowManager::primaryWindowClosed);
        QSignalSpy closed(&manager, &IWindowManager::windowClosed);
        QSignalSpy stopped(first.data(), &ScreenViewModel::deactivated);
        QPointer<QQuickWindow> firstWindow = manager.windowFor(first.data());
        first->tryClose();
        QTRY_VERIFY(!firstWindow);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(primaryClosed.count(), 0);
        QCOMPARE(stopped.count(), 1);
        QVERIFY(primary->isActive() && second->isActive());
        QVERIFY(manager.windowFor(primary.data())->isVisible());
        QVERIFY(manager.windowFor(second.data())->isVisible());
        QVERIFY(!first);
    }
    void primaryGuardAndCleanup() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto auxiliaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> auxiliary = auxiliaryOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        int guardChecks = 0;
        auxiliary->checkCounter = &guardChecks;
        QSignalSpy primaryClosed(&manager, &IWindowManager::primaryWindowClosed);
        primary->allowed = false;
        auxiliary->allowed = false; // 主窗获准退出后的强制收尾不再询问辅助窗。
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(manager.showWindow(std::move(auxiliaryOwner), options));
        QPointer<QQuickWindow> auxiliaryWindow = manager.windowFor(auxiliary.data());
        QSignalSpy stopped(auxiliary.data(), &ScreenViewModel::deactivated);
        QSignalSpy closed(&manager, &IWindowManager::windowClosed);
        primary->tryClose();
        QTRY_COMPARE(primary->checks, 1);
        QVERIFY(primary->isActive() && auxiliary->isActive());
        QCOMPARE(closed.count(), 0);
        primary->allowed = true;
        primary->tryClose();
        QTRY_COMPARE(closed.count(), 1);
        QVERIFY(auxiliaryWindow && auxiliary->isActive());
        QCOMPARE(manager.windowFor(auxiliary.data()), auxiliaryWindow.data());
        QCOMPARE(auxiliary->checks, 0);
        QCOMPARE(stopped.count(), 0);
        QVERIFY(manager.windowFor(primary.data())); // 根 View 保留到 onExit。
        QVERIFY(!manager.showWindow(std::make_unique<WindowProbe>(), options));
        manager.prepareForShutdown();
        QVERIFY(auxiliaryWindow && auxiliary->isActive());
        manager.releaseWindows();
        QVERIFY(!auxiliaryWindow && !auxiliary);
        QCOMPARE(guardChecks, 0);
        QCOMPARE(primaryClosed.count(), 1);
        QCOMPARE(closed.count(), 1);
        manager.releaseWindows();
        QCOMPARE(stopped.count(), 1);
    }
    void auxiliaryDoesNotChangeDialogOwner() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto auxiliaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> auxiliary = auxiliaryOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(manager.showWindow(std::move(auxiliaryOwner), options));
        QQuickWindow *owner = manager.windowFor(primary.data());
        QObject requester;
        auto future = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        QPointer<QQuickWindow> dialog = dialogWindow(owner);
        QVERIFY(dialog);
        QCOMPARE(dialog->transientParent(), owner);
        auxiliary->tryClose();
        QTRY_VERIFY(!auxiliary);
        QVERIFY(dialog && !future.isFinished());
        primary->tryClose();
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
        QVERIFY(!dialog);
        auto rejected = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        QVERIFY(rejected.isFinished());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, rejected.result());
    }

    void auxiliaryFailureIsIsolated() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto healthyOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> healthy = healthyOwner.get();
        auto throwingOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> throwing = throwingOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(!manager.showWindow(std::make_unique<WindowProbe>(), options));
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        QVERIFY(manager.showWindow(std::move(healthyOwner), options));
        QVERIFY(!manager.showWindow(std::make_unique<NonWindowProbe>(), options));
        throwing->failActivate = true;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            (void)manager.showWindow(std::move(throwingOwner), options));
        QVERIFY(primary->isActive() && healthy->isActive());
        QVERIFY(manager.windowFor(primary.data())->isVisible());
        QVERIFY(manager.windowFor(healthy.data())->isVisible());
        QVERIFY(!throwing);
    }
    void auxiliaryUnexpectedDestruction() {
        auto primaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> primary = primaryOwner.get();
        auto auxiliaryOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> auxiliary = auxiliaryOwner.get();
        WindowManager manager;
        WindowCleanup cleanup{manager};
        QVERIFY(manager.showWindow(std::move(primaryOwner)));
        WindowOptions options; options.role = WindowRole::Auxiliary;
        QVERIFY(manager.showWindow(std::move(auxiliaryOwner), options));
        QPointer<QQuickWindow> window = manager.windowFor(auxiliary.data());
        delete window.data();
        QTRY_VERIFY(!auxiliary);
        QVERIFY(primary->isActive() && manager.windowFor(primary.data())->isVisible());
    }

    void normalWindowLoadFailure_data() {
        QTest::addColumn<QString>("kind");
        for (const auto *kind : {"missing", "nonWindow", "remote", "unmapped", "activate"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void normalWindowLoadFailure() {
        QFETCH(QString, kind);
        WindowManager manager;
        std::unique_ptr<DialogProbe> candidate;
        if (kind == "missing") candidate = std::make_unique<MissingWindowProbe>();
        else if (kind == "nonWindow") candidate = std::make_unique<NonWindowProbe>();
        else if (kind == "remote") candidate = std::make_unique<RemoteWindowProbe>();
        else if (kind == "unmapped") candidate = std::make_unique<UnmappedWindowProbe>();
        else candidate = std::make_unique<WindowProbe>();
        QPointer<DialogProbe> observer = candidate.get();
        QSignalSpy initialized(candidate.get(), &ScreenViewModel::isInitializedChanged);
        QSignalSpy closed(candidate.get(), &ScreenViewModel::deactivated);
        if (kind == "activate") {
            candidate->failActivate = true;
            QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                    (void)manager.showWindow(std::move(candidate)));
        } else {
            QVERIFY(!manager.showWindow(std::move(candidate)));
        }
        QCOMPARE(closed.count(), int(kind == "activate"));
        QCOMPARE(initialized.count(), int(kind == "activate"));
        QVERIFY(!observer);
        QVERIFY(QGuiApplication::allWindows().isEmpty());
        QVERIFY(manager.showWindow(std::make_unique<WindowProbe>())); // 失败释放资源后可重试。
        manager.releaseWindows();
    }
    void normalWindowForcedCleanup_data() {
        QTest::addColumn<QString>("target");
        for (const auto *target : {"release", "manager", "window"})
            QTest::newRow(target) << QString::fromLatin1(target);
    }
    void normalWindowForcedCleanup() {
        QFETCH(QString, target);
        auto vmOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> vm = vmOwner.get();
        auto manager = std::make_unique<WindowManager>();
        QVERIFY(manager->showWindow(std::move(vmOwner)));
        QPointer<QQuickWindow> window = ordinaryWindow(vm.data());
        QVERIFY(window);
        QSignalSpy attempted(vm.data(), &ScreenViewModel::attemptingDeactivation);
        connect(vm.data(), &QObject::destroyed, this, [window] { QVERIFY(!window); });
        if (target == "release") manager->releaseWindows();
        if (target == "manager") manager.reset();
        if (target == "window") delete window.data();
        QTRY_VERIFY(!vm && !window);
        QCOMPARE(attempted.count(), 1);
    }
    void normalWindowOldCleanupCannotReleaseNewWindow() {
        WindowManager manager;
        auto previousOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> previous = previousOwner.get();
        QVERIFY(manager.showWindow(std::move(previousOwner)));
        delete manager.windowFor(previous.data()); // 旧清理排队到旧窗口，不能影响后续窗口。
        manager.releaseWindows();
        auto nextOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> next = nextOwner.get();
        QVERIFY(manager.showWindow(std::move(nextOwner)));
        QPointer<QQuickWindow> window = ordinaryWindow(next.data());
        QCoreApplication::processEvents();
        QVERIFY(window && window->isVisible() && next->isActive());
        manager.releaseWindows();
    }
    void normalWindowCloseExceptionIsReportedOnce() {
        WindowManager manager;
        auto vmOwner = std::make_unique<WindowProbe>();
        QPointer<WindowProbe> vm = vmOwner.get(); vm->failClose = true;
        QVERIFY(manager.showWindow(std::move(vmOwner)));
        QSignalSpy attempted(vm.data(), &ScreenViewModel::attemptingDeactivation);
        QSignalSpy failed(&manager, &WindowManager::windowCleanupFailed);
        ordinaryWindow(vm.data())->close();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(attempted.count(), 1);
        manager.releaseWindows();
        QCOMPARE(attempted.count(), 1);
        QCOMPARE(failed.count(), 1);
    }
    void results_data() {
        QTest::addColumn<int>("decision");
        QTest::newRow("接受") << 1;
        QTest::newRow("取消") << 0;
        QTest::newRow("无决定") << -1;
    }
    void results() {
        QFETCH(int, decision);
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        QStringList events;
        auto vm = std::make_unique<DialogProbe>(); vm->events = &events;
        QPointer<DialogProbe> weak = vm.get();
        QSignalSpy active(vm.get(), &ScreenViewModel::isActiveChanged);
        QSignalSpy closed(vm.get(), &ScreenViewModel::deactivated);
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        QVERIFY(weak && weak->isInitialized() && weak->isActive());
        QCOMPARE(weak->parent(), &manager); QVERIFY(!weak->parentViewModel());
        auto *window = dialogWindow(owner); QVERIFY(window);
        QVERIFY(window != owner && window->isTopLevel());
        QCOMPARE(window->modality(), Qt::ApplicationModal);
        QCOMPARE(window->flags() & Qt::WindowType_Mask, Qt::WindowFlags(Qt::Dialog));
        QPointer<QQuickItem> view = dialogView(window);
        QVERIFY(view && view->window() == window);
        // 窗口桥接和内容 ViewHost 均不为模态框根模型建立回收登记。
        QVERIFY(!ViewModelLifetime::find(weak));
        connect(weak, &ScreenViewModel::attemptingDeactivation, this, [&](bool close) {
            if (close) QVERIFY(!view); // 关闭钩子前已销毁借用 VM 的 View。
        });
        DialogResult result = decision < 0 ? DialogResult{} : DialogResult(decision == 1);
        if (result) weak->tryClose(result);
        else weak->tryClose();
        weak->tryClose(!result.value_or(false));
        QVERIFY(manager.busy() && !future.isFinished());
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), result); QVERIFY(!manager.busy());
        QCOMPARE(closed.count(), 1); QCOMPARE(active.count(), 2);
        QVERIFY(!dialogWindow(owner));
        QCOMPARE(events, QStringList({"activate", "close"}));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QVERIFY(!weak);
    }
    void closeDuringActivationIsIgnored_data() {
        QTest::addColumn<int>("decision");
        QTest::addColumn<bool>("nativeClose");
        QTest::newRow("接受后标题栏关闭") << 1 << true;
        QTest::newRow("取消后标题栏关闭") << 0 << true;
        QTest::newRow("空结果后标题栏关闭") << -1 << true;
        QTest::newRow("取消后主动接受") << 0 << false;
    }
    void closeDuringActivationIsIgnored() {
        QFETCH(int, decision);
        QFETCH(bool, nativeClose);
        QObject requester;
        int checks = 0;
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto vm = std::make_unique<DialogProbe>();
        QPointer<DialogProbe> probe = vm.get();
        vm->checkCounter = &checks;
        const DialogResult result = decision < 0 ? DialogResult{} : DialogResult(decision == 1);
        vm->activationAction = [probe, result] { probe->tryClose(result); };
        QSignalSpy closed(probe, &ScreenViewModel::deactivated);
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        // 处理排队的守卫检查，确认激活期间的请求没有被推迟执行。
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QCOMPARE(checks, 0);
        QCOMPARE(closed.count(), 0);
        QVERIFY(manager.busy() && !future.isFinished());
        auto *window = dialogWindow(owner);
        QVERIFY(window && window->isVisible() && probe && probe->isActive());
        if (nativeClose) window->close();
        else probe->tryClose(true);
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), nativeClose ? DialogResult{} : DialogResult(true));
        QCOMPARE(closed.count(), 1);
        QCOMPARE(checks, 1);
        QVERIFY(!manager.busy() && !dialogWindow(owner));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!probe);
    }
    void guard_data() {
        QTest::addColumn<bool>("deferred");
        QTest::newRow("立即") << false; QTest::newRow("延后") << true;
    }
    void resultDuringNativeCloseIsIgnored() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>();
        auto *probe = vm.get();
        probe->deferred = true;
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        QVERIFY(!dialogWindow(owner)->close());
        probe->tryClose(true); // 原生关闭已先发起，不应被后来的结果覆盖。
        QTRY_COMPARE(probe->checks, 1);
        probe->decide(true);
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
    }
    void guard() {
        QFETCH(bool, deferred);
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>(); auto *probe = vm.get();
        probe->deferred = deferred; probe->allowed = false;
        QSignalSpy closed(probe, &ScreenViewModel::deactivated);
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        probe->tryClose(true);
        QTRY_COMPARE(probe->checks, 1);
        probe->tryClose(false); // 等待中不改写结果。
        if (deferred) probe->decide(false);
        QCoreApplication::processEvents();
        QVERIFY(!future.isFinished() && manager.currentDialog() == probe);
        QVERIFY(dialogWindow(owner)->isVisible()); QCOMPARE(closed.count(), 0);
        probe->allowed = true;
        dialogWindow(owner)->close(); // 原 true 结果已丢弃。
        QTRY_COMPARE(probe->checks, 2);
        if (deferred) probe->decide(true);
        QTRY_VERIFY(future.isFinished()); QCOMPARE(future.result(), DialogResult{});
        QCOMPARE(closed.count(), 1);
    }
    void escapeRespectsCloseGuard() {
        WindowManager manager;
        WindowCleanup cleanup{manager};
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>();
        auto *probe = vm.get();
        probe->allowed = false;
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        auto *window = dialogWindow(owner); QVERIFY(window);
        QTest::keyClick(window, Qt::Key_Escape, Qt::ControlModifier);
        QCoreApplication::processEvents();
        QCOMPARE(probe->checks, 0);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_COMPARE(probe->checks, 1);
        QVERIFY(!future.isFinished() && window->isVisible());
        probe->allowed = true;
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
    }
    void qmlVetoAndGuardException() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>(); auto *probe = vm.get(); probe->failGuard = true;
        int checks = 0; probe->checkCounter = &checks;
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        QTest::ignoreMessage(QtWarningMsg, "WindowConductor: close guard failed: 守卫失败");
        probe->tryClose(true); QTRY_COMPARE(probe->checks, 1);
        QVERIFY(!future.isFinished()); probe->failGuard = false;
        QQmlComponent component(qmlEngine(owner));
        component.setData(R"(
            import QtQuick
            Connections {
                required property QtObject dialog
                property bool veto: true
                target: dialog
                function onClosing(event) { if (veto) event.accepted = false }
            }
        )", QUrl());
        std::unique_ptr<QObject> handler(component.createWithInitialProperties({
            {"dialog", QVariant::fromValue(dialogWindow(owner))}}));
        QVERIFY2(handler, qPrintable(component.errorString()));
        probe->tryClose(true); QTRY_COMPARE(probe->checks, 2);
        QVERIFY(!future.isFinished()); QVERIFY(dialogWindow(owner)->isVisible());
        handler->setProperty("veto", false);
        probe->tryClose();
        QTRY_VERIFY(future.isFinished()); QCOMPARE(future.result(), DialogResult{});
        QCOMPARE(checks, 3);
    }
    void directLifecycle() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>(); auto *probe = vm.get();
        QSignalSpy closed(probe, &ScreenViewModel::deactivated);
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        probe->deactivate(false); QVERIFY(!future.isFinished()); QVERIFY(dialogWindow(owner));
        probe->deactivate(true);
        QTRY_VERIFY(future.isFinished()); QCOMPARE(future.result(), DialogResult{});
        QCOMPARE(probe->checks, 0); QCOMPARE(closed.count(), 2);
    }
    void rejectsAndConsumesCandidates() {
        WindowManager manager; QObject requester, parent;
        auto absent = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, absent.result());
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto invalid = manager.showDialogAsync(nullptr, &requester);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, invalid.result());
        auto unmapped = manager.showDialogAsync(std::make_unique<UnmappedDialog>(), &requester);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, unmapped.result());
        auto first = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        auto *current = qobject_cast<ScreenViewModel *>(manager.currentDialog());
        auto next = std::make_unique<DialogProbe>(); QPointer<DialogProbe> consumed = next.get();
        auto busy = manager.showDialogAsync(std::move(next), &requester);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, busy.result()); QVERIFY(!consumed);
        QCOMPARE(manager.currentDialog(), current);
        current->tryClose(); QTRY_VERIFY(first.isFinished()); QCOMPARE(first.result(), DialogResult{});
        auto vm = std::make_unique<DialogProbe>(); consumed = vm.get(); vm->setParent(&parent);
        auto parented = manager.showDialogAsync(std::move(vm), &requester);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, parented.result()); QVERIFY(!consumed);
        vm = std::make_unique<DialogProbe>(); vm->activate();
        auto active = manager.showDialogAsync(std::move(vm), &requester);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, active.result());
        auto absentRequester = manager.showDialogAsync(std::make_unique<DialogProbe>(), nullptr);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, absentRequester.result());
        QThread worker; worker.start(); vm = std::make_unique<DialogProbe>(); consumed = vm.get();
        vm->moveToThread(&worker);
        auto wrongThread = manager.showDialogAsync(std::move(vm), &requester);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, wrongThread.result());
        QTRY_VERIFY(!consumed); worker.quit(); QVERIFY(worker.wait(3000));
    }
    void forcedCleanupDuringGuard_data() {
        QTest::addColumn<QString>("target");
        for (const auto *target : {"requester", "vm", "dialog", "owner", "manager", "release", "prepare"})
            QTest::newRow(target) << QString::fromLatin1(target);
    }
    void forcedCleanupDuringGuard() {
        QFETCH(QString, target);
        auto manager = std::make_unique<WindowManager>();
        QPointer<QQuickWindow> owner = showManagedWindow(*manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto requester = std::make_unique<QObject>();
        auto vm = std::make_unique<DialogProbe>(); vm->deferred = true;
        QPointer<DialogProbe> probe = vm.get();
        auto future = manager->showDialogAsync(std::move(vm), requester.get());
        QPointer<QQuickWindow> dialog = dialogWindow(owner); QVERIFY(dialog);
        QPointer<QQuickItem> view = dialogView(dialog); QVERIFY(view);
        connect(probe, &ScreenViewModel::attemptingDeactivation, this, [view](bool close) {
            if (close) QVERIFY(!view);
        });
        probe->tryClose(true); QTRY_COMPARE(probe->checks, 1);
        auto late = std::move(probe->pending);
        if (target == "requester") requester.reset();
        if (target == "vm") delete probe.data();
        if (target == "dialog") delete dialog.data();
        if (target == "owner") delete owner.data();
        if (target == "manager") manager.reset();
        if (target == "release") manager->releaseWindows();
        if (target == "prepare") manager->prepareForShutdown();
        QTRY_VERIFY(future.isFinished()); QCOMPARE(future.result(), DialogResult{});
        QVERIFY(!dialog && !view); if (manager) QVERIFY(!manager->busy());
        late(true); // 已销毁的桥接不会被迟到许可访问。
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QVERIFY(!probe);
    }
    void lifecycleExceptions_data() {
        QTest::addColumn<bool>("activation");
        QTest::newRow("激活异常") << true; QTest::newRow("关闭异常") << false;
    }
    void lifecycleExceptions() {
        QFETCH(bool, activation);
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        QStringList events;
        auto vm = std::make_unique<DialogProbe>(); QPointer<DialogProbe> probe = vm.get();
        vm->events = &events; vm->failActivate = activation; vm->failClose = !activation;
        QSignalSpy attempted(probe, &ScreenViewModel::attemptingDeactivation);
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        if (!activation) probe->tryClose(true);
        QTRY_VERIFY(future.isFinished());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, future.result());
        QCOMPARE(events, QStringList({"activate", "close"})); QCOMPARE(attempted.count(), 1);
        QVERIFY(!manager.busy() && !dialogWindow(owner));
    }
    void requesterDestroyedDuringDialogActivation() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto requester = std::make_unique<QObject>();
        auto vm = std::make_unique<DialogProbe>();
        QPointer<DialogProbe> probe = vm.get();
        QSignalSpy busy(&manager, &IWindowManager::busyChanged);
        QSignalSpy closed(probe, &ScreenViewModel::deactivated);
        vm->activationAction = [&] {
            requester.reset();
            // 启动栈内先标记关闭，等激活钩子退出后再销毁 View 和停用 VM。
            QVERIFY(manager.busy() && !manager.currentDialog());
            QVERIFY(dialogWindow(owner) && probe->isActive());
            QCOMPARE(closed.count(), 0);
        };
        auto future = manager.showDialogAsync(std::move(vm), requester.get());
        QVERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
        QCOMPARE(future.resultCount(), 1);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(busy.count(), 2);
        QVERIFY(!manager.busy() && !dialogWindow(owner));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!probe);
    }

    void futureContinuationCanOpenNextDialog() {
        QObject requester;
        QFuture<DialogResult> second;
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto vm = std::make_unique<DialogProbe>();
        auto *firstModel = vm.get();
        auto first = manager.showDialogAsync(std::move(vm), &requester);
        connect(firstModel, &ScreenViewModel::attemptingDeactivation, &manager, [&, owner, first](bool close) {
            QVERIFY(close && manager.busy() && !manager.currentDialog());
            QVERIFY(!dialogWindow(owner) && !first.isFinished());
        });
        auto continuation = first.then(QtFuture::Launch::Sync, [&](DialogResult result) {
            QCOMPARE(result, DialogResult(true));
            QVERIFY(!manager.busy() && !manager.currentDialog());
            second = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        });
        firstModel->tryClose(true);
        QTRY_VERIFY(continuation.isFinished());
        QCoreApplication::processEvents();
        QVERIFY(manager.busy() && !second.isFinished());
        auto *next = qobject_cast<ScreenViewModel *>(manager.currentDialog());
        QVERIFY(next && dialogWindow(owner));
        next->tryClose(false);
        QTRY_VERIFY(second.isFinished());
        QCOMPARE(second.result(), DialogResult(false));
        QCOMPARE(first.resultCount(), 1);
        QCOMPARE(second.resultCount(), 1);
    }

    void nestedDialogIsBusy() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        QObject requester;
        auto vm = std::make_unique<DialogProbe>(); auto *probe = vm.get();
        QFuture<DialogResult> nested;
        probe->guardAction = [&] {
            nested = manager.showDialogAsync(std::make_unique<DialogProbe>(), &requester);
        };
        auto future = manager.showDialogAsync(std::move(vm), &requester);
        probe->tryClose(true);
        QTRY_VERIFY(future.isFinished()); QCOMPARE(future.result(), DialogResult(true));
        QVERIFY(nested.isFinished());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, nested.result());
    }
    void destroyedVmCleanupCannotCloseNextDialog() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto requester = std::make_unique<QObject>();
        auto first = manager.showDialogAsync(std::make_unique<DialogProbe>(), requester.get());
        delete manager.currentDialog(); // 清理在旧窗口上下文中排队。
        requester.reset(); // 请求者销毁提前完成并销毁旧窗口。
        QCOMPARE(first.result(), DialogResult{});
        QObject nextRequester;
        auto second = manager.showDialogAsync(std::make_unique<DialogProbe>(), &nextRequester);
        QCoreApplication::processEvents();
        QVERIFY(manager.busy() && !second.isFinished());
        qobject_cast<ScreenViewModel *>(manager.currentDialog())->tryClose();
        QTRY_VERIFY(second.isFinished()); QCOMPARE(second.result(), DialogResult{});
    }
    void failedExternalCloseIsNotRetried() {
        WindowManager manager;
        auto *owner = showManagedWindow(manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto requester = std::make_unique<QObject>();
        auto vm = std::make_unique<DialogProbe>(); auto *probe = vm.get(); vm->failClose = true;
        QSignalSpy attempted(probe, &ScreenViewModel::attemptingDeactivation);
        auto future = manager.showDialogAsync(std::move(vm), requester.get());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, probe->deactivate(true));
        QVERIFY(!future.isFinished() && dialogWindow(owner)->isVisible());
        requester.reset();
        QCOMPARE(attempted.count(), 1); QCOMPARE(future.result(), DialogResult{});
    }
    void pageDeactivationRequestsConfirmationClose_data() {
        QTest::addColumn<bool>("detailPage");
        QTest::addColumn<bool>("veto");
        QTest::newRow("首页正常关闭") << false << false;
        QTest::newRow("首页拒绝后重试") << false << true;
        QTest::newRow("详情正常关闭") << true << false;
        QTest::newRow("详情拒绝后重试") << true << true;
    }
    void pageDeactivationRequestsConfirmationClose() {
        QFETCH(bool, detailPage);
        QFETCH(bool, veto);
        auto manager = std::make_shared<WindowManager>();
        WindowCleanup cleanup{*manager};
        auto *owner = showManagedWindow(*manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto service = std::make_shared<CounterService>();
        QStringList events;
        int decisions = 0;
        HomeViewModel home(service, manager);
        DetailViewModel detail(service, manager);
        ScreenViewModel *page = detailPage ? static_cast<ScreenViewModel *>(&detail) : &home;
        page->activate();
        home.add(2);
        auto openConfirmation = [&] {
            if (detailPage) detail.canClose([&](bool allowed) { QVERIFY(!allowed); ++decisions; });
            else home.reset();
        };
        openConfirmation();
        QPointer<ScreenViewModel> confirmation = qobject_cast<ScreenViewModel *>(manager->currentDialog()); QVERIFY(confirmation);
        auto *window = dialogWindow(owner); QVERIFY(window);
        QSignalSpy completed(confirmation, &ScreenViewModel::deactivated);
        connect(page, &ScreenViewModel::deactivated, this, [&](bool) { events << "页面停用"; });
        connect(confirmation, &ScreenViewModel::deactivated, this, [&](bool close) {
            QVERIFY(close); events << "弹窗关闭";
        });
        QQmlComponent component(qmlEngine(owner));
        component.setData(R"(
            import QtQuick
            Connections {
                required property QtObject dialog
                property bool veto: false
                property int attempts: 0
                target: dialog
                function onClosing(event) { ++attempts; if (veto) event.accepted = false }
            }
        )", QUrl());
        std::unique_ptr<QObject> handler(component.createWithInitialProperties({
            {"dialog", QVariant::fromValue(window)}, {"veto", veto}}));
        QVERIFY2(handler, qPrintable(component.errorString()));
        page->deactivate(false);
        QCOMPARE(events, QStringList{"页面停用"});
        QVERIFY(!window->property("dialogResult").isValid());
        QVERIFY(manager->busy() && confirmation->isActive());
        if (veto) {
            QTRY_COMPARE(handler->property("attempts").toInt(), 1);
            QVERIFY(manager->busy() && window->isVisible());
            QCOMPARE(completed.count(), 0);
            page->activate();
            QTest::ignoreMessage(QtWarningMsg, detailPage ? "Detail: exit confirmation failed" : "Home: reset confirmation failed");
            openConfirmation(); // 新候选被忙状态拒绝，不能覆盖原弹窗引用。
            if (detailPage) QTRY_COMPARE(decisions, 1);
            else QTRY_VERIFY(!home.resetPending());
            QCOMPARE(manager->currentDialog(), confirmation.data());
            handler->setProperty("veto", false);
            page->deactivate(false);
            QCOMPARE(handler->property("attempts").toInt(), 1); // 第二次守卫尚在排队。
        }
        QTRY_VERIFY(!manager->busy());
        QCOMPARE(completed.count(), 1);
        QCOMPARE(events.last(), QString("弹窗关闭"));
        if (detailPage) QTRY_COMPARE(decisions, veto ? 2 : 1);
        QCOMPARE(home.count(), 2);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!confirmation);
        page->activate();
        page->deactivate(false); // 原弱引用已失效，不再请求已销毁的确认框。
        QVERIFY(!manager->busy());
        QCOMPARE(completed.count(), 1);
    }
    void homeIgnoresOldResultAndDestroyedRequester() {
        auto windows = std::make_shared<TestWindowManager>();
        windows->autoComplete = false; windows->deferCancellation = true;
        auto service = std::make_shared<CounterService>();
        HomeViewModel home(service, windows); home.activate(); home.add(2); home.reset();
        home.deactivate(); home.activate(); home.reset();
        windows->deferred->addResult(DialogResult(true)); windows->deferred->finish();
        QCoreApplication::processEvents();
        QCOMPARE(home.count(), 2); QVERIFY(home.resetPending());
        windows->complete(false); QTRY_VERIFY(!home.resetPending());
        auto manager = std::make_shared<WindowManager>();
        WindowCleanup cleanup{*manager};
        auto *owner = showManagedWindow(*manager, std::make_unique<WindowProbe>()); QVERIFY(owner);
        auto requester = std::make_unique<HomeViewModel>(service, manager);
        requester->activate(); requester->reset(); QVERIFY(manager->busy());
        requester.reset(); QVERIFY(!manager->busy()); QCOMPARE(service->count(), 2);
    }
    void homeConfirmationAndCancellation() {
        auto windows = std::make_shared<TestWindowManager>(); windows->autoComplete = false;
        auto service = std::make_shared<CounterService>();
        HomeViewModel home(service, windows); home.activate(); home.add(3);
        home.reset(); home.reset();
        QCOMPARE(windows->requests, 1);
        QCOMPARE(windows->lastOptions.title, QStringLiteral("重置计数"));
        QVERIFY(home.resetPending()); QVERIFY(!home.canReset()); QCOMPARE(home.count(), 3);
        windows->complete(false);
        QTRY_VERIFY(!home.resetPending()); QCOMPARE(home.count(), 3);
        home.reset(); windows->complete(true);
        QTRY_COMPARE(home.count(), 0);
        home.add(2); home.reset(); home.deactivate(false);
        QCOMPARE(windows->cancellations, 1);
        QVERIFY(!home.resetPending()); QCOMPARE(home.count(), 2);
        home.activate(); home.reset();
        QTest::ignoreMessage(QtWarningMsg, "Home: reset confirmation failed"); windows->fail();
        QTRY_VERIFY(!home.resetPending()); QCOMPARE(home.count(), 2);
        home.reset(); windows->complete(true); QTRY_COMPARE(home.count(), 0);
    }
};
QTEST_MAIN(WindowManagerTests)
#include "tst_windowmanager.moc"
