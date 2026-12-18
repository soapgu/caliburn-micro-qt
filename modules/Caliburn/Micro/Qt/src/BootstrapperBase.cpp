#include "FrameworkLog.h"
#include "IoCBinding.h"
#include "RootLifetime.h"
#include <CaliburnMicroQt/BootstrapperBase.h>
#include <CaliburnMicroQt/ViewLocator.h>
#include <QQmlEngine>
#include <CaliburnMicroQt/WindowManager.h>
#include <QDebug>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QThread>
#include <exception>

namespace {
// 单步清理失败时继续释放其余资源，异常不跨越 Qt 信号边界。
template<class Action>
bool tryCleanup(const char *stage, Action action) noexcept
{
    try {
        action();
        return true;
    } catch (const std::exception &error) {
        qCCritical(FrameworkLog::bootstrapper).noquote() << "Bootstrapper:" << stage << error.what();
    } catch (...) {
        qCCritical(FrameworkLog::bootstrapper).noquote() << "Bootstrapper:" << stage << "failed with an unknown exception";
    }
    return false;
}
}

BootstrapperBase::BootstrapperBase(QGuiApplication &app)
    : m_app(app), m_root(std::make_unique<BootstrapDetail::RootLifetime>())
{
    connect(&m_app, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_state != State::Running) return;
        prepareExit(ExitMode::NotifyApplication);
    });
}

BootstrapperBase::~BootstrapperBase()
{
    // 正常清理由 run 完成；基类析构不调用派生类退出钩子。
    shutdown(ExitMode::CleanupOnly);
}

int BootstrapperBase::run()
{
    if (QThread::currentThread() != m_app.thread() || thread() != m_app.thread()) {
        fail(QStringLiteral("Bootstrapper must be created and run on the application thread"));
        return 1;
    }
    if (m_state != State::Ready) {
        fail(QStringLiteral("Bootstrapper can only run once per instance"));
        return 1;
    }

    qCDebug(FrameworkLog::bootstrapper).noquote() << "Starting bootstrapper:" << FrameworkLog::identity(this);
    const bool previousQuitPolicy = m_app.quitOnLastWindowClosed();
    const auto restoreQuitPolicy = qScopeGuard([this, previousQuitPolicy] {
        m_app.setQuitOnLastWindowClosed(previousQuitPolicy);
    });
    m_app.setQuitOnLastWindowClosed(false);
    int exitCode = 1;
    try {
        if (initialize()) {
            m_state = State::Running;
            qCInfo(FrameworkLog::bootstrapper).noquote() << "Startup completed:" << FrameworkLog::identity(this);
            exitCode = m_app.exec();
        }
    } catch (const std::exception &error) {
        qCCritical(FrameworkLog::bootstrapper).noquote() << "Bootstrapper: startup or execution failed:" << error.what();
    } catch (...) {
        fail(QStringLiteral("Startup or execution failed with an unknown exception"));
    }
    // 此时派生类仍然完整；在事件循环返回后释放 QML 对象。
    shutdown(ExitMode::NotifyApplication);
    const int result = exitCode == 0 && m_cleanupFailed ? 1 : exitCode;
    qCInfo(FrameworkLog::bootstrapper) << "Bootstrapper exited; exit code:" << result;
    return result;
}

bool BootstrapperBase::initialize()
{
    qCDebug(FrameworkLog::bootstrapper) << "Configuring application";
    m_state = State::Configuring;
    if (!configure())
        return fail(QStringLiteral("configure failed"));
    m_state = State::ResolvingServices;
    std::shared_ptr<IWindowManager> service;
    if (m_instanceProvider) {
        m_iocBinding = std::make_unique<IoCDetail::Binding>(m_instanceProvider);
        service = m_instanceProvider->windowManager();
    } else {
        service = std::make_shared<WindowManager>();
    }
    if (!selectWindowService(std::move(service)))
        return false;
    if (!ViewLocator::freeze())
        return fail(QStringLiteral("ViewLocator freeze failed"));
    m_state = State::Starting;
    onStartup();
    if (!m_root->displaySucceeded())
        return fail(QStringLiteral("onStartup did not display the root window successfully"));
    return true;
}

bool BootstrapperBase::setInstanceProvider(std::shared_ptr<IInstanceProvider> provider)
{
    if (m_state != State::Configuring)
        return fail(QStringLiteral("Instance provider can only be set during configure"));
    if (!provider)
        return fail(QStringLiteral("Instance provider must not be null"));
    if (m_instanceProvider)
        return fail(QStringLiteral("Instance provider can only be set once"));
    m_instanceProvider = std::move(provider);
    return true;
}

void BootstrapperBase::disconnectWindowService() noexcept
{
    disconnect(m_windowClosedConnection);
    disconnect(m_windowCleanupConnection);
    m_windowClosedConnection = {};
    m_windowCleanupConnection = {};
}

bool BootstrapperBase::selectWindowService(std::shared_ptr<IWindowManager> service)
{
    if (!service || service->thread() != m_app.thread())
        return fail(QStringLiteral("Window service must belong to the application thread"));
    auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(service.get());
    if (!lifecycle)
        return fail(QStringLiteral("Window service must implement IWindowManagerLifecycle"));
    m_windowManager = std::move(service);
    m_windowLifecycle = lifecycle;
    // 已取得清理能力的同线程候选即纳入失败清理，包括 parent／订阅验证失败。
    if (m_windowManager->parent())
        return fail(QStringLiteral("Window service must have no QObject parent"));
    m_windowCleanupConnection = m_windowLifecycle->subscribeWindowCleanupFailed(
            this, [this] { m_cleanupFailed = true; });
    if (!m_windowCleanupConnection)
        return fail(QStringLiteral("Window service cleanup subscription failed"));
    m_windowClosedConnection = connect(m_windowManager.get(), &IWindowManager::windowClosed,
            this, [this](QObject *model) {
        if (model && model == m_root->model()) {
            QMetaObject::invokeMethod(this, [this] {
                // 主窗已获准关闭，避免 quit() 再向辅助窗发送可被拦截的关闭事件。
                if (m_state == State::Running) m_app.exit(0);
            }, Qt::QueuedConnection);
        }
    });
    QQmlEngine::setObjectOwnership(m_windowManager.get(), QQmlEngine::CppOwnership);
    return true;
}

bool BootstrapperBase::displayRootView(const QMetaObject *type, QVariant (*typedModel)(QObject *),
                                       RootViewOptions options, const std::optional<QString> &context)
{
    if (m_state != State::Starting) {
        m_root->failDisplay();
        return fail(QStringLiteral("The root window can only be displayed during onStartup"));
    }
    if (!m_root->beginDisplay())
        return fail(QStringLiteral("Only one root window can be displayed"));
    auto markFailed = qScopeGuard([this] { m_root->failDisplay(); });

    const auto found = m_factories.constFind(type);
    if (found == m_factories.cend())
        return fail(QStringLiteral("No factory registered for the root type"));
    auto model = (*found)(m_windowManager);
    if (!model)
        return fail(QStringLiteral("Root factory returned a null model"));
    if (model->parent() || model->thread() != m_app.thread())
        return fail(QStringLiteral("Root model must have no QObject parent and belong to the application thread"));

    m_root->adopt(std::move(model), this);
    if (!m_root->isShowing()) return false; // 工厂重入时保留根对象，跳过窗口创建。
    options.window.role = WindowRole::Primary;
    if (!m_windowManager->showWindow(typedModel(m_root->model()), options.window, context))
        return false;
    if (auto *window = m_windowManager->windowFor(m_root->model())) {
        connect(window, &QObject::destroyed, this, [this] {
            if (m_state != State::Starting && m_state != State::Running) return;
            m_cleanupFailed = true;
            QMetaObject::invokeMethod(this, [this] {
                if (m_state == State::Running) m_app.exit(1);
            }, Qt::QueuedConnection);
        });
    }
    markFailed.dismiss();
    return m_root->finishDisplay();
}

void BootstrapperBase::notifyExit() noexcept
{
    if (m_exitNotified) return;
    m_exitNotified = true;
    if (!tryCleanup("Execute onExit", [this] { onExit(); }))
        m_cleanupFailed = true;
}

void BootstrapperBase::prepareWindows() noexcept
{
    if (m_windowLifecycle && !tryCleanup("Prepare window shutdown", [this] {
            m_windowLifecycle->prepareForShutdown();
        })) m_cleanupFailed = true;
}

void BootstrapperBase::prepareExit(ExitMode mode) noexcept
{
    // aboutToQuit 和最终清理均可准备窗口，根关闭和退出通知各自防重。
    prepareWindows();
    if (!tryCleanup("Close root model", [this] { m_root->closeOnce(); }))
        m_cleanupFailed = true;
    if (mode == ExitMode::NotifyApplication) notifyExit();
}

void BootstrapperBase::releaseResources() noexcept
{
    // View 先于其借用的 VM 销毁。即使业务仍持有窗口服务，也显式释放窗口资源。
    if (m_windowLifecycle && !tryCleanup("Release windows", [this] {
            m_windowLifecycle->releaseWindows();
        })) m_cleanupFailed = true;
    m_root->releaseModel();
    m_factories.clear();
    disconnectWindowService();
    m_windowLifecycle = nullptr;
    m_iocBinding.reset();
    m_windowManager.reset();
    m_instanceProvider.reset();
}

void BootstrapperBase::shutdown(ExitMode mode) noexcept
{
    if (m_state == State::Stopping || m_state == State::Stopped)
        return;
    qCDebug(FrameworkLog::bootstrapper).noquote() << "Releasing application resources:" << FrameworkLog::identity(this);
    m_state = State::Stopping;
    prepareExit(mode);
    releaseResources();
    m_state = State::Stopped;
}

bool BootstrapperBase::fail(const QString &message) const
{
    qCCritical(FrameworkLog::bootstrapper).noquote() << "Bootstrapper:" << message;
    return false;
}
