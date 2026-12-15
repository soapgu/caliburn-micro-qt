#include "ManagedWindow.h"
#include "FrameworkLog.h"
#include "WindowConductor.h"
#include <CaliburnMicroQt/ScreenExtensions.h>
#include <CaliburnMicroQt/WindowOptions.h>
#include <QQmlApplicationEngine>
#include <QQuickWindow>

namespace WindowDetail {

ManagedWindow::ManagedWindow(QObject *model) : m_model(model) {}

ManagedWindow::~ManagedWindow()
{
    // 强制释放时，先解除关联、销毁借用模型的 View，再兜底关闭模型。
    m_bridge.reset();
    m_engine.reset();
    closeModel();
}

QQuickWindow *ManagedWindow::window() const { return m_window.data(); }

bool ManagedWindow::create(const QVariant &viewModel, const WindowOptions &options, const QUrl &url)
{
    if (auto *deactivator = qobject_cast<IDeactivate *>(m_model.data())) {
        deactivator->subscribeAttemptingDeactivation(this, [this](bool close) {
            if (close) m_closeAttempted = true;
        });
    }
    QQmlEngine::setObjectOwnership(m_model, QQmlEngine::CppOwnership);
    m_engine = std::make_unique<QQmlApplicationEngine>();
    m_engine->setInitialProperties({{QStringLiteral("viewModel"), viewModel},
                                    {QStringLiteral("visible"), false}});
    m_engine->load(url);
    const auto roots = m_engine->rootObjects();
    m_window = roots.size() == 1 ? qobject_cast<QQuickWindow *>(roots.first()) : nullptr;
    if (!m_window) {
        qCWarning(FrameworkLog::window).noquote()
                << "WindowManager: Window view failed to load or its root is not a window:" << url.toString();
        return false;
    }
    if (!m_model) {
        qCWarning(FrameworkLog::window, "WindowManager: Window model was destroyed during view creation");
        return false;
    }
    if (options.screen) m_window->setScreen(options.screen);
    if (options.flags) m_window->setFlags(*options.flags);
    if (options.geometry) m_window->setGeometry(*options.geometry);
    return true;
}

bool ManagedWindow::activateAndShow(const WindowOptions &options)
{
    m_bridge = std::make_unique<WindowConductor>(m_window, m_model);
    connect(m_bridge.get(), &WindowConductor::windowClosed, this, &ManagedWindow::onClosed);
    // 主动销毁引擎前会先释放桥接，只有意外销毁才请求延迟清理。
    auto requestRelease = [this] { emit releaseRequested(); };
    connect(m_model, &QObject::destroyed, m_bridge.get(), requestRelease);
    connect(m_window, &QObject::destroyed, m_bridge.get(), requestRelease);

    m_window->create();
    QPointer<ManagedWindow> self = this;
    m_lifecycleStarted = true;
    ScreenExtensions::tryActivate(m_model.data());
    if (!self || !m_window || !m_model) {
        qCWarning(FrameworkLog::window, "WindowManager: Window or model became unavailable during activation");
        return false;
    }
    if (m_closed) return true;
    if (options.visibility) m_window->setVisibility(*options.visibility);
    else m_window->show();
    if (options.activateOnShow && m_window->isVisible()) m_window->requestActivate();
    return true;
}

void ManagedWindow::detach()
{
    if (m_bridge) m_bridge->detach();
}

void ManagedWindow::onClosed()
{
    if (m_closed) return;
    m_closed = true;
    QPointer<ManagedWindow> self = this;
    closeModel();
    if (self) emit closed();
}

void ManagedWindow::closeModel() noexcept
{
    if (!m_model || !m_lifecycleStarted || m_closeAttempted) return;
    m_closeAttempted = true;
    try {
        ScreenExtensions::tryDeactivate(m_model.data(), true);
    } catch (const std::exception &error) {
        qCCritical(FrameworkLog::window).noquote() << "WindowManager: model close failed:" << error.what();
        emit cleanupFailed();
    } catch (...) {
        qCCritical(FrameworkLog::window, "WindowManager: model close failed with an unknown exception");
        emit cleanupFailed();
    }
}

}
