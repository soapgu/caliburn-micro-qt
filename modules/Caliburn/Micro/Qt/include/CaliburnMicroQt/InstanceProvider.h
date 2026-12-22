#pragma once
#include <memory>
#include <utility>

// Injector 只需提供 create<T>()，框架不依赖具体 DI 库。
template<class Injector>
class InstanceProvider
{
public:
    explicit InstanceProvider(Injector injector) : m_injector(std::move(injector)) {}

    template<class T> std::shared_ptr<T> resolve()
    { return m_injector.template create<std::shared_ptr<T>>(); }

    template<class T> std::unique_ptr<T> create()
    { return m_injector.template create<std::unique_ptr<T>>(); }

private:
    Injector m_injector;
};

template<class Injector>
auto makeInstanceProvider(Injector injector)
{
    return std::make_shared<InstanceProvider<Injector>>(std::move(injector));
}
