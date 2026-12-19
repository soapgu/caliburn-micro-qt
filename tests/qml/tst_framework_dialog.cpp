#include "../support/DialogWindowSupport.h"
#include <CaliburnMicroQt/ConfirmActionViewModel.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <CaliburnMicroQt/WindowManager.h>
#include <QDir>
#include <QFile>
#include <QPalette>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlExtensionPlugin>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>
#include <memory>
#include <stdexcept>

Q_IMPORT_QML_PLUGIN(CaliburnMicroQtPlugin)

static std::unique_ptr<ConfirmActionViewModel> confirmation()
{
    return std::make_unique<ConfirmActionViewModel>(
        ConfirmationRequest{QStringLiteral("测试"), QStringLiteral("确认操作")});
}

class FrameworkDialogTests : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QVERIFY(ViewLocator::registerView<ScreenViewModel>(QUrl("qrc:/tests/fixtures/FrameworkWindow.qml")));
    }

    void windowTitle_data()
    {
        QTest::addColumn<bool>("viaInterface");
        QTest::addColumn<bool>("withOptions");
        QTest::addColumn<QString>("title");
        for (const bool viaInterface : {false, true}) {
            const auto prefix = viaInterface ? QByteArray("接口/") : QByteArray("具体类/");
            QTest::newRow((prefix + "省略选项").constData()) << viaInterface << false << QString();
            QTest::newRow((prefix + "显式空标题").constData()) << viaInterface << true << QStringLiteral("");
            QTest::newRow((prefix + "中文标题").constData()) << viaInterface << true << QStringLiteral("原生窗口标题");
        }
    }

    void windowTitle()
    {
        QFETCH(bool, viaInterface);
        QFETCH(bool, withOptions);
        QFETCH(QString, title);
        WindowManager manager;
        WindowCleanup cleanup{manager};
        auto *owner = showManagedWindow(manager, std::make_unique<ScreenViewModel>());
        QVERIFY(owner);
        QObject requester;
        auto model = confirmation();
        auto *vm = model.get();
        const DialogOptions options{title};
        QFuture<DialogResult> future;
        if (viaInterface) {
            IWindowManager *service = &manager;
            future = withOptions ? service->showDialogAsync(std::move(model), &requester, options)
                                 : service->showDialogAsync(std::move(model), &requester);
        } else {
            future = withOptions ? manager.showDialogAsync(std::move(model), &requester, options)
                                 : manager.showDialogAsync(std::move(model), &requester);
        }
        auto *window = dialogWindow(owner);
        QVERIFY(window);
        QCOMPARE(window->title(), title);
        QCOMPARE(vm->title(), QStringLiteral("测试"));
        bool hasBodyTitle = false;
        for (auto *item : window->findChildren<QQuickItem *>())
            if (item->property("text").toString() == vm->title()) hasBodyTitle = true;
        QVERIFY(hasBodyTitle);
        QCOMPARE(window->transientParent(), owner);
        QCOMPARE(window->screen(), owner->screen());
        QCOMPARE(window->modality(), Qt::ApplicationModal);
        QCOMPARE(window->flags() & Qt::WindowType_Mask, Qt::WindowFlags(Qt::Dialog));
        vm->tryClose(false);
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult(false));
    }

    void backgroundColor_data()
    {
        QTest::addColumn<bool>("viaInterface");
        QTest::addColumn<QColor>("backgroundColor");
        for (const bool viaInterface : {false, true}) {
            const auto prefix = viaInterface ? QByteArray("接口/") : QByteArray("具体类/");
            QTest::newRow((prefix + "系统颜色").constData()) << viaInterface << QColor();
            QTest::newRow((prefix + "固定颜色").constData()) << viaInterface << QColor("#FFFFFF");
        }
    }

    void backgroundColor()
    {
        QFETCH(bool, viaInterface);
        QFETCH(QColor, backgroundColor);
        const auto originalPalette = QGuiApplication::palette();
        const auto restorePalette = qScopeGuard([originalPalette] {
            QGuiApplication::setPalette(originalPalette);
        });
        auto palette = originalPalette;
        palette.setColor(QPalette::Window, QColor("#425364"));
        QGuiApplication::setPalette(palette);
        WindowManager manager;
        WindowCleanup cleanup{manager};
        auto *owner = showManagedWindow(manager, std::make_unique<ScreenViewModel>());
        QVERIFY(owner);
        QObject requester;
        // 同一服务先后使用指定、默认、另一指定和默认颜色，检查配置不会残留。
        for (const auto &color : {backgroundColor, QColor(), QColor("#ABCDEF"), QColor()}) {
            const DialogOptions options{QStringLiteral("背景色测试"), color};
            auto model = confirmation();
            auto *vm = model.get();
            auto future = viaInterface
                ? static_cast<IWindowManager *>(&manager)->showDialogAsync(std::move(model), &requester, options)
                : manager.showDialogAsync(std::move(model), &requester, options);
            auto *window = dialogWindow(owner);
            QVERIFY(window);
            QCOMPARE(window->color(), color.isValid() ? color : palette.color(QPalette::Window));
            // 两次调色板变化均需遵循本次弹窗的配置。
            for (const auto &systemColor : {QColor("#738495"), QColor("#263748")}) {
                palette.setColor(QPalette::Window, systemColor);
                QGuiApplication::setPalette(palette);
                QTRY_COMPARE(window->color(), color.isValid() ? color : systemColor);
            }
            vm->tryClose(false);
            QTRY_VERIFY(future.isFinished());
            QCOMPARE(future.result(), DialogResult(false));
            QTRY_VERIFY(!dialogWindow(owner));
        }
    }

    void registryMapping()
    {
        WindowManager manager;
        auto model = confirmation();
        const QUrl defaultUrl(QStringLiteral("qrc:/qt/qml/Caliburn/Micro/Qt/ConfirmActionView.qml"));
        QCOMPARE(ViewLocator::viewUrl(model.get()), defaultUrl); // 无 Bootstrapper、无显式登记。
        const QString mode = qEnvironmentVariable("CMQT_CONFIRM_MAPPING");
        QUrl selected = defaultUrl;
        QString expectedName;
        QTemporaryDir brokenRoot;
        QVERIFY(brokenRoot.isValid());
        const QUrl applicationRoot(QStringLiteral("qrc:/confirm-override/"));
        if (mode == "missingRoot") {
            QVERIFY(ViewLocator::addSearchRoot({QUrl("qrc:/absent-root/")}));
        } else if (mode == "broken" || mode == "wrongType") {
            // 文件存在且已选定，装配失败必须结束请求，不能再使用框架候选。
            QVERIFY(QDir(brokenRoot.path()).mkdir(QStringLiteral("views")));
            QFile file(brokenRoot.filePath(QStringLiteral("views/ConfirmActionView.qml")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray source = mode == "broken" ? QByteArray("import QtQuick; Item { invalid syntax")
                : QByteArray("import QtQuick; import Caliburn.Micro.Qt 1.0; Item { required property WindowManager viewModel }");
            QCOMPARE(file.write(source), qint64(source.size()));
            file.close();
            QVERIFY(ViewLocator::addSearchRoot({QUrl::fromLocalFile(brokenRoot.path())}));
            selected = QUrl::fromLocalFile(file.fileName());
        } else if (!mode.isEmpty()) {
            if (mode == "restricted") {
                QVERIFY(ViewLocator::addSearchRoot({applicationRoot, QStringLiteral("Application")}));
                QCOMPARE(ViewLocator::viewUrl(model.get()), defaultUrl); // 全局类型不匹配应用前缀。
            }
            const QUrl searchRoot = mode == "flat"
                ? QUrl(QStringLiteral("qrc:/confirm-override/views/")) : applicationRoot;
            QVERIFY(ViewLocator::addSearchRoot({searchRoot}));
            selected = QUrl(QStringLiteral("qrc:/confirm-override/views/ConfirmActionView.qml"));
            QCOMPARE(ViewLocator::viewUrl(model.get()), selected);
            expectedName = QStringLiteral("conventionConfirm");
        }
        if (mode == "override" || mode == "missing") {
            selected = QUrl(mode == "missing" ? QStringLiteral("qrc:/tests/absent-confirm.qml")
                : QStringLiteral("qrc:/tests/fixtures/OverrideConfirm.qml"));
            expectedName = QStringLiteral("overrideConfirm");
            QVERIFY(ViewLocator::registerView<ConfirmActionViewModel>(selected));
            QVERIFY(ViewLocator::registerView<ConfirmActionViewModel>(selected));
            QTest::ignoreMessage(QtWarningMsg, "ViewLocator: conflicting type mapping ConfirmActionViewModel context: <default>");
            QVERIFY(!ViewLocator::registerView<ConfirmActionViewModel>(defaultUrl));
        }
        QCOMPARE(ViewLocator::viewUrl(model.get()), selected);
        QVERIFY(ViewLocator::freeze());
        QTest::ignoreMessage(QtWarningMsg, "ViewLocator: registration rejected after freeze");
        QVERIFY(!ViewLocator::registerView<ConfirmActionViewModel>(defaultUrl));
        auto *window = showManagedWindow(manager, std::make_unique<ScreenViewModel>());
        QVERIFY(window);
        QObject requester;
        auto *vm = model.get();
        auto future = manager.showDialogAsync(std::move(model), &requester);
        if (mode == "missing" || mode == "broken" || mode == "wrongType") {
            QTRY_VERIFY(future.isFinished());
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, future.result());
            QVERIFY(!manager.busy());
            return;
        }
        auto *host = dialogWindow(window);
        QVERIFY(host);
        auto *view = dialogView(host);
        QVERIFY(view);
        if (!expectedName.isEmpty())
            QCOMPARE(view->objectName(), expectedName);
        vm->accept();
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult(true));
        auto cancelModel = confirmation();
        vm = cancelModel.get();
        auto canceled = manager.showDialogAsync(std::move(cancelModel), &requester);
        vm->cancel();
        QTRY_VERIFY(canceled.isFinished());
        QCOMPARE(canceled.result(), DialogResult(false));
    }

    void managedWindowsKeepBusinessLayout()
    {
        auto secondModel = std::make_unique<ScreenViewModel>();
        QPointer<ScreenViewModel> secondObserver = secondModel.get();
        WindowManager manager, other;
        auto *first = showManagedWindow(manager, std::make_unique<ScreenViewModel>());
        auto *second = showManagedWindow(other, std::move(secondModel));
        QVERIFY(first && second && first != second);
        auto *layout = first->findChild<QQuickItem *>(QStringLiteral("businessLayout"));
        QVERIFY(layout);
        const QSizeF businessSize(layout->width(), layout->height());
        QVERIFY(!first->findChild<QQuickItem *>(QStringLiteral("dialogHost")));
        QVERIFY(!manager.showWindow(std::make_unique<ScreenViewModel>()));
        QObject requester;
        auto future = manager.showDialogAsync(confirmation(), &requester);
        QVERIFY(dialogWindow(first));
        QVERIFY(!dialogWindow(second) && !other.busy());
        QCOMPARE(QSizeF(layout->width(), layout->height()), businessSize);
        qobject_cast<ScreenViewModel *>(manager.currentDialog())->tryClose();
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
        QCOMPARE(QSizeF(layout->width(), layout->height()), businessSize);
        manager.releaseWindows();
        QVERIFY(second->isVisible() && secondObserver && secondObserver->isActive());
    }

    void oldManualHostIsUnavailable()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import Caliburn.Micro.Qt 1.0; DialogHostState {}", QUrl());
        QVERIFY(component.isError());
    }

    void destructionCompletesRequest_data()
    {
        QTest::addColumn<QString>("kind");
        for (const auto *kind : {"prepare", "release", "window", "manager", "requester"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }

    void destructionCompletesRequest()
    {
        QFETCH(QString, kind);
        auto manager = std::make_unique<WindowManager>();
        QPointer<QQuickWindow> window = showManagedWindow(*manager, std::make_unique<ScreenViewModel>());
        auto requester = std::make_unique<QObject>();
        QVERIFY(window);
        auto model = confirmation();
        QPointer<ConfirmActionViewModel> weak = model.get();
        auto future = manager->showDialogAsync(std::move(model), requester.get());
        auto *host = dialogWindow(window);
        QVERIFY(host);
        QPointer<QQuickItem> view = dialogView(host);
        QVERIFY(view);
        QStringList order;
        connect(view, &QObject::destroyed, this, [&] { order << "view"; });
        connect(weak, &QObject::destroyed, this, [&] { order << "vm"; });
        if (kind == "prepare") manager->prepareForShutdown();
        if (kind == "release") manager->releaseWindows();
        if (kind == "window") delete window.data();
        if (kind == "manager") manager.reset();
        if (kind == "requester") requester.reset();
        QTRY_VERIFY(future.isFinished());
        QCOMPARE(future.result(), DialogResult{});
        if (manager) QVERIFY(!manager->busy());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!view && !weak);
        QCOMPARE(order, QStringList({"view", "vm"}));
    }
};

QTEST_MAIN(FrameworkDialogTests)
#include "tst_framework_dialog.moc"
