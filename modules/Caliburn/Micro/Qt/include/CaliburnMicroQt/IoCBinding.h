#pragma once

#include <CaliburnMicroQt/InstanceError.h>
#include <memory>

namespace IoCDetail {
struct BindingIdentity;

// 模板入口须对应用可见。仅供框架内部使用，凭据的生存期由启动器管理。
class Binding final
{
public:
    template<class P>
    explicit Binding(const std::shared_ptr<P> &provider)
        : m_identity(prepare(typeid(P), bool(provider))), m_clear(&clear<P>)
    {
        // 全部检查和分配都已完成。先写入强类型弱引用，最后发布全局身份。
        slot<P>() = {provider, m_identity};
        publish(m_identity);
    }

    ~Binding() noexcept;
    Binding(const Binding &) = delete;
    Binding &operator=(const Binding &) = delete;

    template<class P>
    static std::shared_ptr<P> current(const InstanceRequest &request, InstanceOperation operation)
    {
        const auto identity = currentIdentity(typeid(P), request, operation);
        const auto &entry = slot<P>();
        if (entry.identity.lock() != identity)
            throw InstanceError(InstanceErrorCode::CreationFailed, operation, request,
                                QStringLiteral("IoC 绑定身份不匹配"));
        auto provider = entry.provider.lock();
        if (!provider)
            throw InstanceError(InstanceErrorCode::CreationFailed, operation, request,
                                QStringLiteral("IoC Provider 已失效"));
        return provider;
    }

private:
    using Identity = std::shared_ptr<BindingIdentity>;
    static Identity prepare(std::type_index type, bool hasProvider);
    static void publish(const Identity &identity) noexcept;
    static Identity currentIdentity(std::type_index type, const InstanceRequest &request,
                                    InstanceOperation operation);

    template<class P>
    struct Slot {
        std::weak_ptr<P> provider;
        std::weak_ptr<BindingIdentity> identity;
    };

    template<class P>
    static Slot<P> &slot() noexcept
    {
        static Slot<P> entry;
        return entry;
    }

    template<class P>
    static void clear(const Identity &identity) noexcept
    {
        auto &entry = slot<P>();
        if (entry.identity.lock() == identity)
            entry = {};
    }

    Identity m_identity;
    void (*m_clear)(const Identity &) noexcept;
};
} // namespace IoCDetail
