#include "DialogSession.h"
#include "DialogWindow.h"
#include "FrameworkLog.h"
#include "WindowConductor.h"
#include <CaliburnMicroQt/IChild.h>
#include <CaliburnMicroQt/IWindowManager.h>
#include <CaliburnMicroQt/ScreenExtensions.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <QQmlEngine>
#include <QQuickItem>
#include <stdexcept>
#include <utility>

namespace WindowDetail {

DialogSession::DialogSession(IWindowManager &service) : m_service(service)
{
    m_promise.start();
}

DialogSession::~DialogSession() = default;

QObject *DialogSession::currentDialog() const
{
    if (m_state == State::Starting || (m_state == State::Active && m_window)) return m_model.data();
    return nullptr;
}

bool DialogSession::reject(std::exception_ptr error)
{
    qCWarning(FrameworkLog::window).noquote() << "Dialog request rejected:" << FrameworkLog::exceptionMessage(error);
    m_state = State::Finished;
    m_promise.setException(error);
    m_promise.finish();
    return false;
}

bool DialogSession::prepare(std::unique_ptr<QObject> model, QObject *requester,
                            bool blocked, QQuickWindow *owner, const std::optional<QString> &context)
{
    if (model && model->thread() != m_service.thread()) {
        model.release()->deleteLater();
        return reject(std::make_exception_ptr(std::invalid_argument("WindowManager: dialog model belongs to another thread")));
    }
    auto *child = qobject_cast<IChild *>(model.get());
    auto *activator = qobject_cast<IActivate *>(model.get());
    if (!model || !requester || model->parent() || (child && child->parentViewModel())
            || (activator && activator->isActive()) || requester->thread() != m_service.thread())
        return reject(std::make_exception_ptr(std::invalid_argument("WindowManager: invalid dialog model or requester")));
    if (!WindowViewBinding::canBind(model.get()))
        return reject(std::make_exception_ptr(std::invalid_argument("WindowManager: dialog model already has an associated window")));
    if (blocked)
        return reject(std::make_exception_ptr(std::runtime_error("WindowManager: a dialog request is already pending")));
    if (!owner)
        return reject(std::make_exception_ptr(std::runtime_error("WindowManager: no usable owner window")));
    if (ViewLocator::viewUrl(model.get(), context).isEmpty())
        return reject(std::make_exception_ptr(std::runtime_error("WindowManager: dialog model has no view mapping")));

    m_owner = owner;
    m_previousFocus = owner->activeFocusItem();
    m_modelIdentity = FrameworkLog::identity(model.get());
    model->setParent(&m_service);
    QQmlEngine::setObjectOwnership(model.get(), QQmlEngine::CppOwnership);
    m_model = model.release();
    m_connections << connect(requester, &QObject::destroyed, this, &DialogSession::cancel)
                  << connect(m_model, &QObject::destroyed, this, &DialogSession::objectDestroyed);
    if (auto *deactivator = qobject_cast<IDeactivate *>(m_model.data())) {
        m_connections << deactivator->subscribeAttemptingDeactivation(this, [this](bool close) {
            if (close) m_closeAttempted = true;
        });
    }
    return true;
}

void DialogSession::start(QQmlEngine *engine, const DialogOptions &options, const std::optional<QString> &context)
{
    try {
        // busyChanged 的同步观察者可能已经取消请求。
        if (m_state == State::Starting) createWindow(engine, options, context);
    } catch (...) {
        m_error = std::current_exception();
        m_state = State::Closing;
    }
    if (m_state == State::Closing) {
        finish(false);
        return;
    }
    m_state = State::Active;
}

void DialogSession::createWindow(QQmlEngine *engine, const DialogOptions &options,
                                 const std::optional<QString> &context)
{
    auto window = std::make_unique<DialogWindow>(options.backgroundColor);
    window->setTitle(options.title);
    window->setTransientParent(m_owner);
    window->setScreen(m_owner->screen());
    window->loadView(engine, m_model, context);
    if (!m_model || m_state == State::Closing)
        throw std::runtime_error("WindowManager: dialog became unavailable during view creation");

    QQmlEngine::setObjectOwnership(window.get(), QQmlEngine::CppOwnership);
    window->QObject::setParent(&m_service);
    m_window = window.release();
    m_window->positionOnOwner(*m_owner);
    m_bridge = std::make_unique<WindowConductor>(m_window, m_model, nullptr, true);
    m_connections << connect(m_bridge.get(), &WindowConductor::windowClosed,
                             this, [this](DialogResult result) {
        if (m_window) complete(result, true);
    }, Qt::QueuedConnection);
    m_connections << connect(m_window, &QObject::destroyed, this, &DialogSession::objectDestroyed);
    connect(m_window, &DialogWindow::dismissRequested, m_bridge.get(), &WindowConductor::requestClose);
    m_lifecycleStarted = true;
    ScreenExtensions::tryActivate(m_model.data());
    if (m_state == State::Closing) return;

    // 激活结束后才创建原生窗口，丢弃激活钩子中 tryClose 暂存的结果。
    m_window->setProperty("dialogResult", QVariant());
    m_window->create();
    m_window->show();
    m_window->requestActivate();
    if (auto *view = m_window->viewItem()) view->forceActiveFocus(Qt::PopupFocusReason);
    qCInfo(FrameworkLog::window).noquote() << "Dialog shown:" << FrameworkLog::identity(m_window.data())
                                         << "model:" << m_modelIdentity;
    emit shown();
}

void DialogSession::objectDestroyed()
{
    // 等 VM 的销毁通知或窗口子树析构完成后再清理。队列只属于当前会话。
    if (m_state == State::Starting) {
        cancel();
        return;
    }
    if (m_state == State::Active)
        QMetaObject::invokeMethod(this, &DialogSession::cancel, Qt::QueuedConnection);
}

void DialogSession::cancel()
{
    complete(std::nullopt, false);
}

void DialogSession::complete(DialogResult result, bool restoreFocus)
{
    if (m_state != State::Starting && m_state != State::Active) return;
    const bool starting = m_state == State::Starting;
    m_state = State::Closing;
    m_result = result;
    // 启动期间不销毁当前调用栈仍在使用的窗口和模型。
    if (!starting) finish(restoreFocus);
}

void DialogSession::finish(bool restoreFocus)
{
    m_state = State::Finishing;
    for (const auto &connection : std::as_const(m_connections)) disconnect(connection);
    m_bridge.reset();
    // 同步销毁借用模型的 View/Loader，再执行尚未尝试的关闭生命周期。
    delete m_window.data();
    if (m_model && m_lifecycleStarted && !m_closeAttempted) {
        try { ScreenExtensions::tryDeactivate(m_model.data(), true); }
        catch (...) { if (!m_error) m_error = std::current_exception(); }
    }
    if (m_model) m_model->deleteLater();
    if (restoreFocus) restoreFocusLater();
    if (m_error)
        qCWarning(FrameworkLog::window).noquote() << "Dialog failed:" << m_modelIdentity
                                               << "reason:" << FrameworkLog::exceptionMessage(m_error);
    else
        qCInfo(FrameworkLog::window).noquote() << "Dialog completed:" << m_modelIdentity
                                            << "result:" << (m_result ? (*m_result ? "accepted" : "rejected") : "cancelled");
    // 服务先解除登记，再交付结果。此通知返回时会话可能已经销毁。
    emit readyToFinish();
}

void DialogSession::restoreFocusLater()
{
    QMetaObject::invokeMethod(&m_service, [service = &m_service, owner = m_owner, previous = m_previousFocus] {
        if (service->busy() || !owner || !owner->isVisible()) return;
        // prepareForShutdown 会保留主窗，但已经解除其所属关系。
        if (owner->property(ownerProperty).value<QObject *>() != service) return;
        owner->requestActivate();
        auto *focus = previous && previous->window() == owner && previous->isVisible()
                && previous->isEnabled() ? previous.data() : owner->contentItem();
        if (focus && focus->isVisible() && focus->isEnabled()) {
            qCDebug(FrameworkLog::window).noquote() << "Restoring focus:" << FrameworkLog::identity(focus);
            focus->forceActiveFocus(Qt::PopupFocusReason);
        }
    }, Qt::QueuedConnection);
}

void DialogSession::resolve()
{
    m_state = State::Finished;
    if (m_error) m_promise.setException(m_error);
    else m_promise.addResult(m_result);
    m_promise.finish();
}

}
