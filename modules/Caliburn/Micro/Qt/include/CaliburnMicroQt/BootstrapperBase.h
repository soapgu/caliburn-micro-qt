#pragma once

#include <QObject>
#include <CaliburnMicroQt/WindowOptions.h>
#include <CaliburnMicroQt/IoC.h>
#include <CaliburnMicroQt/IoCBinding.h>
#include <CaliburnMicroQt/ProviderTraits.h>
#include <QHash>
#include <CaliburnMicroQt/IWindowManager.h>
#include <QPointer>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

class QGuiApplication;
class IWindowManagerLifecycle;

// 根窗口角色固定为 Primary，其余设置委托窗口服务。
struct RootViewOptions { WindowOptions window; };

// 方法采用 Qt 风格 camelCase，与 Caliburn.Micro 保持概念对应。
// 运行单个根窗口；应用在 configure 中提供映射和对象工厂。
class BootstrapperBase : public QObject
{
    friend class IoC;

public:
    explicit BootstrapperBase(QGuiApplication &app);
    ~BootstrapperBase() override;

    // 在应用主线程调用一次，返回事件循环退出码或失败码。
    int run();

protected:
    virtual bool configure() = 0;
    virtual void onStartup() {}
    // 启动中途失败也会调用，须允许应用资源尚未创建。
    virtual void onExit() {}

    // 先检查登记时机，避免无效调用触发应用工厂的副作用。
    template<class AppIoC, class... Args>
    [[nodiscard]] bool configureIoC(Args&&... args)
    {
        if (!canRegisterProvider()) return false;
        return setInstanceProvider(AppIoC::makeProvider(std::forward<Args>(args)...));
    }

    // 仅配置阶段设置一次；登记不解析，引用保留至退出清理结束。
    template<class P>
    [[nodiscard]] bool setInstanceProvider(std::shared_ptr<P> provider)
    {
        if constexpr (IoCDetail::canResolve<P, IWindowManager>) {
            if (!provider)
                return fail(QStringLiteral("Instance provider must not be null"));
            return registerProvider({
                [provider] { return std::make_unique<IoCDetail::Binding>(provider); },
                [provider] { return provider->template resolve<IWindowManager>(); }
            });
        } else {
            static_assert(IoCDetail::canResolve<P, IWindowManager>,
                          "setInstanceProvider 要求 resolve<IWindowManager>() 返回 std::shared_ptr<IWindowManager>");
        }
    }

    // 只读取当前服务。configure() 期间尚未解析，run() 返回后已释放。
    [[nodiscard]] std::shared_ptr<IWindowManager> windowManager() const noexcept
    {
        return m_windowManager;
    }

    template<class T>
    [[nodiscard]] bool registerRootFactory(
            std::function<std::unique_ptr<T>()> factory)
    {
        static_assert(std::is_base_of_v<QObject, T>, "根模型必须继承 QObject");
        if (m_state != State::Configuring)
            return fail(QStringLiteral("Root factories can only be registered during configure"));
        const auto *type = &T::staticMetaObject;
        if (m_factories.contains(type))
            return fail(QStringLiteral("Duplicate root factory registration"));

        if (!factory)
            return fail(QStringLiteral("Root factory must not be empty"));

        // 在 T 仍然可知时转交所有权，QML 的 required 属性收到具体类型的指针。
        m_factories.insert(type, [this, factory = std::move(factory)](
                const WindowOptions &options, const std::optional<QString> &context) {
            auto model = factory();
            if (m_display != DisplayState::Showing) return false; // 工厂重入。
            QPointer<QObject> observer = model.get();
            if (!m_windowManager->showWindow(std::move(model), options, context)) return false;
            observeRootWindow(observer);
            return true;
        });
        return true;
    }

    template<class T>
    [[nodiscard]] bool displayRootViewFor(RootViewOptions options = {},
                                         const std::optional<QString> &context = std::nullopt)
    {
        static_assert(std::is_base_of_v<QObject, T>, "根模型必须继承 QObject");
        return displayRootView(&T::staticMetaObject, options, context);
    }

private:
    enum class State { Ready, Configuring, ResolvingServices, Starting, Running, Stopping, Stopped };
    enum class DisplayState { NotRequested, Showing, Shown, Failed };
    using RootFactory = std::function<bool(const WindowOptions &, const std::optional<QString> &)>;

    struct ProviderRegistration {
        std::function<std::unique_ptr<IoCDetail::Binding>()> bind;
        std::function<std::shared_ptr<IWindowManager>()> resolveWindowManager;
    };

    bool canRegisterProvider() const;
    bool registerProvider(ProviderRegistration registration);
    bool initialize();
    bool selectWindowService(std::shared_ptr<IWindowManager> service);
    bool displayRootView(const QMetaObject *type, RootViewOptions options,
                         const std::optional<QString> &context);
    void observeRootWindow(QObject *model);
    bool fail(const QString &message) const;
    void prepareExit() noexcept;
    void releaseResources() noexcept;

    QGuiApplication &m_app;
    State m_state = State::Ready;
    QHash<const QMetaObject *, RootFactory> m_factories;
    DisplayState m_display = DisplayState::NotRequested;
    std::shared_ptr<IWindowManager> m_windowManager;
    IWindowManagerLifecycle *m_windowLifecycle = nullptr; // 借用同一服务的能力。
    std::optional<ProviderRegistration> m_instanceProvider;
    std::unique_ptr<IoCDetail::Binding> m_iocBinding;
    QMetaObject::Connection m_windowClosedConnection;
    QMetaObject::Connection m_windowCleanupConnection;
    bool m_cleanupFailed = false;
};

template<class... Args>
bool IoC::Configure(BootstrapperBase &bootstrapper, Args&&... args)
{
    return bootstrapper.configureIoC<IoCAdapter>(std::forward<Args>(args)...);
}
