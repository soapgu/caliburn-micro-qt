#pragma once
#include <CaliburnMicroQt/IoCBinding.h>
#include <CaliburnMicroQt/InstanceError.h>
#include <CaliburnMicroQt/ProviderTraits.h>

// 按安装时的具体 Provider 类型访问。每次调用持有强引用，绑定类型不匹配时拒绝访问。
template<class Provider>
class TypedIoC
{
public:
    template<class T> static std::shared_ptr<T> Get()
    {
        if constexpr (IoCDetail::canResolve<Provider, T>) {
            return IoCDetail::Binding::current<Provider>()->template resolve<T>();
        } else {
            static_assert(IoCDetail::canResolve<Provider, T>,
                          "Get<T>() 要求 Provider 提供返回 std::shared_ptr<T> 的 resolve<T>()");
        }
    }

    template<class T> static std::unique_ptr<T> Create()
    {
        if constexpr (IoCDetail::canCreate<Provider, T>) {
            return IoCDetail::Binding::current<Provider>()->template create<T>();
        } else {
            static_assert(IoCDetail::canCreate<Provider, T>,
                          "Create<T>() 要求 Provider 提供返回 std::unique_ptr<T> 的 create<T>()");
        }
    }
};

// 同一个工厂决定启动时创建的 Provider 和 Get/Create 使用的类型。
template<auto Factory>
class ApplicationIoC
    : public TypedIoC<IoCDetail::ProviderOf<Factory>>
{
    static_assert(Factory != nullptr, "ApplicationIoC 的工厂函数不能为空");

public:
    static constexpr auto makeProvider = Factory;
};

class BootstrapperBase;
// 使用全局入口的应用在装配头文件中定义唯一的 IoCAdapter。
struct IoCAdapter;

namespace IoCDetail {

// 仅在调用 Get/Create 时才需要适配器的完整定义。
template<class Adapter>
struct Access
{
    template<class T> static std::shared_ptr<T> Get()
    {
        return Adapter::template Get<T>();
    }

    template<class T> static std::unique_ptr<T> Create()
    {
        return Adapter::template Create<T>();
    }
};

} // namespace IoCDetail

class IoC final : public IoCDetail::Access<IoCAdapter>
{
public:
    IoC() = delete;

    // 仅在 BootstrapperBase::configure() 中调用，配置成功后由启动器发布绑定。
    template<class... Args>
    [[nodiscard]] static bool Configure(BootstrapperBase &bootstrapper, Args&&... args);
};
