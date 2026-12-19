#pragma once

#include <CaliburnMicroQt/IWindowManager.h>
#include <CaliburnMicroQt/IWindowManagerLifecycle.h>
#include <QPointer>
#include <vector>

namespace WindowDetail {
class ManagedWindow;
class DialogSession;
}

class QQmlEngine;
class QQuickWindow;

class WindowManager : public IWindowManager, public IWindowManagerLifecycle
{
    Q_OBJECT
    Q_INTERFACES(IWindowManagerLifecycle)
    QML_ELEMENT
    QML_UNCREATABLE("Window service is created by the framework")
public:
    explicit WindowManager(QObject *parent = nullptr);
    ~WindowManager() override;
    QQuickWindow *windowFor(QObject *viewModel) const override;
    // 停用普通窗口桥接、结束弹窗并停用主模型，保留 View 和模型供退出钩子访问。
    void prepareForShutdown() override;
    // 先释放辅助窗再释放主窗，包括窗口各自的模型。
    void releaseWindows() override;
    QMetaObject::Connection subscribeWindowCleanupFailed(
            QObject *context, std::function<void()> callback) override;
    bool busy() const override;
    QObject *currentDialog() const override;
    QFuture<DialogResult> showDialogAsync(std::unique_ptr<QObject> viewModel,
                                         QObject *requester,
                                         const DialogOptions &options = {},
                                         const std::optional<QString> &context = std::nullopt) override;
signals:
    // 普通窗口关闭生命周期异常已捕获；应用可据此保留失败退出码。
    void windowCleanupFailed();
protected:
    bool showWindowCore(std::unique_ptr<QObject> model, const QVariant &typedModel,
                        const WindowOptions &options, const std::optional<QString> &context) override;
private:
    using ManagedWindow = WindowDetail::ManagedWindow;
    using DialogSession = WindowDetail::DialogSession;

    ManagedWindow *findWindow(QObject *model) const;
    void managedWindowClosed(ManagedWindow *managed);
    void releaseManagedWindow(ManagedWindow *managed);
    void releaseAuxiliaryWindows();

    [[nodiscard]] bool attachToWindow(QQuickWindow *window);
    void detachFromWindow();
    void finishDialog();

    std::unique_ptr<ManagedWindow> m_managedWindow;
    std::vector<std::unique_ptr<ManagedWindow>> m_auxiliaryWindows;
    std::unique_ptr<DialogSession> m_dialogSession;
    // 弹窗借用主窗口及其引擎，退出准备阶段即解除关联。
    QPointer<QQuickWindow> m_window;
    QPointer<QQmlEngine> m_engine;
    QMetaObject::Connection m_engineDestroyed;
    QMetaObject::Connection m_windowDestroyed;
    bool m_releasing = false;
    bool m_prepared = false;
    bool m_destroying = false;
};
