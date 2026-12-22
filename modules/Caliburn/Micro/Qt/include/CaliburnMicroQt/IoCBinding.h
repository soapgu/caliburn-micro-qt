#pragma once

#include <CaliburnMicroQt/InstanceError.h>
#include <any>
#include <memory>
#include <typeindex>

namespace IoCDetail {

// 启动器独占 Binding，活动指针借用其地址，绑定期间对象不可移动。
class Binding final
{
public:
    template<class P>
    explicit Binding(const std::shared_ptr<P> &provider)
        : m_provider(std::weak_ptr<P>(provider)), m_providerType(typeid(P))
    {
        if (!provider)
            throw std::invalid_argument("IoC provider must not be null");
        activate();
    }

    ~Binding() noexcept;
    Binding(const Binding &) = delete;
    Binding &operator=(const Binding &) = delete;
    Binding(Binding &&) = delete;
    Binding &operator=(Binding &&) = delete;

    template<class P>
    static std::shared_ptr<P> current()
    {
        const auto &binding = active();
        const auto *weak = std::any_cast<std::weak_ptr<P>>(&binding.m_provider);
        if (!weak)
            throw InstanceError(InstanceErrorCode::ProviderTypeMismatch,
                                std::string("IoC Provider 类型不匹配，请求 ") + typeid(P).name()
                                    + "，当前绑定 " + binding.m_providerType.name());

        auto provider = weak->lock();
        if (!provider)
            throw InstanceError(InstanceErrorCode::ProviderExpired, "IoC Provider 已失效");
        return provider;
    }

private:
    void activate();
    static const Binding &active();

    std::any m_provider;
    std::type_index m_providerType; // 仅用于诊断，any 的类型是 weak_ptr<P>。
};
} // namespace IoCDetail
