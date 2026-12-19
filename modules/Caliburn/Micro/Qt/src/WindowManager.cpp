#include <CaliburnMicroQt/WindowManager.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <CaliburnMicroQt/IChild.h>
#include "DialogSession.h"
#include "FrameworkLog.h"
#include "ManagedWindow.h"
#include "WindowViewBinding.h"
#include <QQmlEngine>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QThread>
#include <algorithm>

namespace {
using WindowDetail::ownerProperty;

bool failWindow(const QString &message)
{
    qCWarning(FrameworkLog::window).noquote() << "WindowManager:" << message;
    return false;
}
}

WindowManager::WindowManager(QObject *parent) : IWindowManager(parent) {}

WindowManager::~WindowManager()
{
    m_destroying = true;
    releaseWindows();
}

WindowManager::ManagedWindow *WindowManager::findWindow(QObject *model) const
{
    if (m_managedWindow && m_managedWindow->model() == model) return m_managedWindow.get();
    for (const auto &entry : m_auxiliaryWindows)
        if (entry->model() == model) return entry.get();
    return nullptr;
}

QQuickWindow *WindowManager::windowFor(QObject *viewModel) const
{
    if (QThread::currentThread() != thread() || !viewModel) return nullptr;
    auto *managed = findWindow(viewModel);
    return managed ? managed->window() : nullptr;
}

bool WindowManager::showWindowCore(std::unique_ptr<QObject> candidate, const QVariant &typedModel,
                                   const WindowOptions &options, const std::optional<QString> &context)
{
    auto *model = candidate.get();
    if (model && model->thread() != QThread::currentThread()) {
        candidate.release()->deleteLater();
        return failWindow(QStringLiteral("Window model belongs to another thread"));
    }
    if (QThread::currentThread() != thread())
        return failWindow(QStringLiteral("Showing a window requires the service thread"));
    auto *child = qobject_cast<IChild *>(model);
    if (!model || model->parent() || (child && child->parentViewModel()))
        return failWindow(QStringLiteral("Window model must be non-null and have no parent"));
    const bool primary = options.role == WindowRole::Primary;
    if (m_destroying || m_releasing || m_prepared || busy()
            || (primary && (m_managedWindow || m_window))
            || (!primary && (!m_managedWindow || m_managedWindow->isClosed() || !m_window)))
        return failWindow(QStringLiteral("Primary window unavailable, already registered, or window service busy"));
    if (findWindow(model) || !WindowViewBinding::canBind(model))
        return failWindow(QStringLiteral("Window model already has an associated window"));
    if ((options.geometry && !options.geometry->isValid())
            || (options.screen && options.screen->thread() != thread()))
        return failWindow(QStringLiteral("Invalid window geometry or screen"));
    const QUrl url = ViewLocator::viewUrl(model, context);
    if (url.isEmpty() || (url.scheme() != QStringLiteral("qrc") && !url.isLocalFile()))
        return failWindow(QStringLiteral("Window view must have a local or qrc mapping"));

    auto entry = std::make_unique<ManagedWindow>(std::move(candidate));
    QPointer<ManagedWindow> managed = entry.get();
    connect(managed, &ManagedWindow::closed, this, [this, managed] { managedWindowClosed(managed); });
    connect(managed, &ManagedWindow::cleanupFailed, this, &WindowManager::windowCleanupFailed);
    // 排队到当前窗口对象，提前释放时尚未执行的清理随它一起取消。
    connect(managed, &ManagedWindow::releaseRequested, managed,
            [this, managed] { releaseManagedWindow(managed); }, Qt::QueuedConnection);
    if (primary) m_managedWindow = std::move(entry);
    else m_auxiliaryWindows.push_back(std::move(entry));

    auto rollback = qScopeGuard([&] {
        if (managed) releaseManagedWindow(managed);
    });
    if (!managed->create(typedModel, options, url)) return false;
    // 激活钩子可使用主窗及其引擎打开弹窗。
    if (primary && !attachToWindow(managed->window()))
        return failWindow(QStringLiteral("Failed to attach the managed window"));
    if (!managed->activateAndShow(options)) return false;
    rollback.dismiss();
    if (managed && !managed->isClosed())
        qCInfo(FrameworkLog::window).noquote() << "Window shown:" << FrameworkLog::identity(managed->window())
                                             << "model:" << FrameworkLog::identity(managed->model()) << "URL:" << url.toString();
    return true;
}

void WindowManager::managedWindowClosed(ManagedWindow *managed)
{
    QPointer<QObject> model = managed->model();
    if (managed == m_managedWindow.get()) {
        // 普通窗口资源保留到 releaseWindows()，供 onExit 使用。
        if (m_dialogSession) m_dialogSession->cancel();
        emit primaryWindowClosed();
    } else {
        QMetaObject::invokeMethod(managed, [this, managed] { releaseManagedWindow(managed); }, Qt::QueuedConnection);
    }
    emit windowClosed(model.data());
}

QMetaObject::Connection WindowManager::subscribeWindowCleanupFailed(
        QObject *context, std::function<void()> callback)
{
    if (!context || !callback || context->thread() != thread()) return {};
    return connect(this, &WindowManager::windowCleanupFailed, context, std::move(callback),
                   Qt::DirectConnection);
}

void WindowManager::prepareForShutdown()
{
    if (QThread::currentThread() != thread()) {
        failWindow(QStringLiteral("Shutdown preparation requires the service thread"));
        return;
    }
    if (m_prepared) return;
    m_prepared = true;
    QScopedValueRollback releasing(m_releasing, true);
    if (m_managedWindow) m_managedWindow->detach();
    for (const auto &entry : m_auxiliaryWindows)
        entry->detach();
    detachFromWindow();
    // 外部 exit() 可绕过 Close 事件。主模型在 onExit 前停用，View 仍存活。
    if (m_managedWindow) m_managedWindow->closeModel();
}

void WindowManager::releaseManagedWindow(ManagedWindow *managed)
{
    // 先移出登记表，再由局部对象析构释放资源，避免关闭钩子查到旧窗口。
    std::unique_ptr<ManagedWindow> entry;
    if (m_managedWindow.get() == managed) {
        releaseAuxiliaryWindows();
        detachFromWindow();
        entry = std::move(m_managedWindow);
    } else {
        auto found = std::find_if(m_auxiliaryWindows.begin(), m_auxiliaryWindows.end(),
                [managed](const auto &candidate) { return candidate.get() == managed; });
        if (found == m_auxiliaryWindows.end()) return;
        entry = std::move(*found);
        m_auxiliaryWindows.erase(found);
    }
}

void WindowManager::releaseAuxiliaryWindows()
{
    // 清理期间拒绝生命周期钩子重入创建窗口，避免遍历不断增长。
    QScopedValueRollback releasing(m_releasing, true);
    while (!m_auxiliaryWindows.empty()) releaseManagedWindow(m_auxiliaryWindows.back().get());
}

void WindowManager::releaseWindows()
{
    if (QThread::currentThread() != thread()) {
        failWindow(QStringLiteral("Window release requires the service thread"));
        return;
    }
    if (m_releasing) return;
    QScopedValueRollback releasing(m_releasing, true);
    // 派生服务可能在准备阶段抛出异常，最终释放只补齐基类自身的清理。
    if (!m_prepared) WindowManager::prepareForShutdown();
    if (m_managedWindow) releaseManagedWindow(m_managedWindow.get());
    else releaseAuxiliaryWindows();
    m_prepared = false;
}

bool WindowManager::attachToWindow(QQuickWindow *window)
{
    if (QThread::currentThread() != thread() || !window || window->thread() != thread()
            || m_destroying) {
        qCWarning(FrameworkLog::window, "WindowManager: invalid owner window or thread");
        return false;
    }
    if (m_window == window) return true;
    if (m_window || busy()) {
        qCWarning(FrameworkLog::window, "WindowManager: detach the current owner window before attaching another one");
        return false;
    }
    auto *engine = qmlEngine(window);
    if (!engine || engine->thread() != thread()) {
        qCWarning(FrameworkLog::window, "WindowManager: window has no usable QML engine");
        return false;
    }
    if (window->property(ownerProperty).value<QObject *>()) {
        qCWarning(FrameworkLog::window, "WindowManager: target window already has a window service");
        return false;
    }
    window->setProperty(ownerProperty, QVariant::fromValue(static_cast<QObject *>(this)));
    qCDebug(FrameworkLog::window).noquote() << "Owner window attached:" << FrameworkLog::identity(window);
    m_window = window;
    m_engine = engine;
    m_engineDestroyed = connect(engine, &QObject::destroyed, this, [this] { detachFromWindow(); });
    m_windowDestroyed = connect(window, &QObject::destroyed, this, [this] { detachFromWindow(); });
    return true;
}

void WindowManager::detachFromWindow()
{
    if (QThread::currentThread() != thread()) {
        qCWarning(FrameworkLog::window, "WindowManager: detaching requires the service thread");
        return;
    }
    if (m_window) qCDebug(FrameworkLog::window).noquote() << "Owner window detached:" << FrameworkLog::identity(m_window.data());
    disconnect(m_engineDestroyed);
    disconnect(m_windowDestroyed);
    if (m_window && m_window->property(ownerProperty).value<QObject *>() == this)
        m_window->setProperty(ownerProperty, QVariant());
    m_window = nullptr;
    m_engine = nullptr;
    if (m_dialogSession) m_dialogSession->cancel();
}

bool WindowManager::busy() const { return bool(m_dialogSession); }

QObject *WindowManager::currentDialog() const
{
    return m_dialogSession ? m_dialogSession->currentDialog() : nullptr;
}

QFuture<DialogResult> WindowManager::showDialogAsync(
        std::unique_ptr<QObject> vm, QObject *requester, const DialogOptions &options,
        const std::optional<QString> &context)
{
    qCDebug(FrameworkLog::window) << "Dialog requested";
    auto session = std::make_unique<DialogSession>(*this);
    auto future = session->future();
    auto *owner = m_engine && m_managedWindow && !m_managedWindow->isClosed() ? m_window.data() : nullptr;
    if (!session->prepare(std::move(vm), requester, busy() || m_destroying, owner, context))
        return future;

    connect(session.get(), &DialogSession::shown, this, &WindowManager::currentDialogChanged);
    connect(session.get(), &DialogSession::readyToFinish, this, &WindowManager::finishDialog);
    m_dialogSession = std::move(session);
    emit busyChanged();
    m_dialogSession->start(m_engine, options, context);
    return future;
}

void WindowManager::finishDialog()
{
    // 局部持有旧会话，通知或 Future 续接可立即打开下一次弹窗。
    auto session = std::move(m_dialogSession);
    emit currentDialogChanged();
    emit busyChanged();
    session->resolve();
}
