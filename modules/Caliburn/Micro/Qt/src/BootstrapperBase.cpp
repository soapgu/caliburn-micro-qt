#include "FrameworkLog.h"
#include "IoCBinding.h"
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
    : m_app(app)
{
    connect(&m_app, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_state != State::Running) return;
        prepareExit();
    });
}

BootstrapperBase::~BootstrapperBase()
{
    // 正常清理由 run 完成；基类析构不调用派生类退出钩子。
    if (m_windowManager) releaseResources();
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
    prepareExit();
    releaseResources();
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
    if (m_display != DisplayState::Shown)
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
    m_windowClosedConnection = connect(m_windowManager.get(), &IWindowManager::primaryWindowClosed,
            this, [this] {
        // 排队处理启动期间的关闭，避免 quit() 再向辅助窗发送可被拦截的关闭事件。
        if (m_state == State::Running) m_app.exit(0);
    }, Qt::QueuedConnection);
    QQmlEngine::setObjectOwnership(m_windowManager.get(), QQmlEngine::CppOwnership);
    return true;
}

bool BootstrapperBase::displayRootView(const QMetaObject *type, RootViewOptions options,
                                       const std::optional<QString> &context)
{
    if (m_state != State::Starting || m_display != DisplayState::NotRequested) {
        m_display = DisplayState::Failed;
        return fail(QStringLiteral("Display a single root window during onStartup only"));
    }
    m_display = DisplayState::Showing;
    const auto found = m_factories.constFind(type);
    if (found == m_factories.cend()) {
        m_display = DisplayState::Failed;
        return fail(QStringLiteral("No factory registered for the root type"));
    }
    options.window.role = WindowRole::Primary;
    // 工厂或激活钩子重入时，外层成功不能覆盖内层失败。
    if (!(*found)(options.window, context) || m_display != DisplayState::Showing) {
        m_display = DisplayState::Failed;
        return false;
    }
    m_display = DisplayState::Shown;
    return true;
}

void BootstrapperBase::observeRootWindow(QObject *model)
{
    if (auto *window = m_windowManager->windowFor(model)) {
        connect(window, &QObject::destroyed, this, [this] {
            if (m_state != State::Starting && m_state != State::Running) return;
            m_cleanupFailed = true;
            QMetaObject::invokeMethod(this, [this] {
                if (m_state == State::Running) m_app.exit(1);
            }, Qt::QueuedConnection);
        });
    }
}

void BootstrapperBase::prepareExit() noexcept
{
    if (m_state == State::Stopping || m_state == State::Stopped) return;
    m_state = State::Stopping;
    if (m_windowLifecycle && !tryCleanup("Prepare window shutdown", [this] {
            m_windowLifecycle->prepareForShutdown();
        })) m_cleanupFailed = true;
    if (!tryCleanup("Execute onExit", [this] { onExit(); }))
        m_cleanupFailed = true;
}

void BootstrapperBase::releaseResources() noexcept
{
    qCDebug(FrameworkLog::bootstrapper).noquote() << "Releasing application resources:" << FrameworkLog::identity(this);
    // 显式打破窗口服务与模型的持有环。模型及工厂析构期间仍可访问 IoC。
    if (m_windowLifecycle && !tryCleanup("Release windows", [this] {
            m_windowLifecycle->releaseWindows();
        })) m_cleanupFailed = true;
    m_factories.clear();
    disconnect(m_windowClosedConnection);
    disconnect(m_windowCleanupConnection);
    m_windowLifecycle = nullptr;
    m_iocBinding.reset();
    m_windowManager.reset();
    m_instanceProvider.reset();
    m_state = State::Stopped;
}

bool BootstrapperBase::fail(const QString &message) const
{
    qCCritical(FrameworkLog::bootstrapper).noquote() << "Bootstrapper:" << message;
    return false;
}
