#pragma once

#include <memory>
#include <type_traits>
#include <utility>

namespace IoCDetail {

template<class>
inline constexpr bool alwaysFalse = false;

// 从工厂签名取得 Provider 类型，推导过程不会调用工厂。
template<class Factory>
struct ProviderFactoryTraits
{
    static_assert(alwaysFalse<Factory>,
                  "ApplicationIoC 要求工厂函数返回 std::shared_ptr<P>");
};

template<class P, bool NoThrow, class... Args>
struct ProviderFactoryTraits<std::shared_ptr<P> (*)(Args...) noexcept(NoThrow)>
{
    using Provider = P;
};

template<auto Factory>
using ProviderOf = typename ProviderFactoryTraits<decltype(Factory)>::Provider;

// 只检查本次请求的表达式和返回类型，具体依赖能否构造由后端判断。
template<class P, class T, class = void>
inline constexpr bool canResolve = false;

template<class P, class T>
inline constexpr bool canResolve<P, T, std::void_t<decltype(std::declval<P &>().template resolve<T>())>> =
    std::is_same_v<decltype(std::declval<P &>().template resolve<T>()), std::shared_ptr<T>>;

template<class P, class T, class = void>
inline constexpr bool canCreate = false;

template<class P, class T>
inline constexpr bool canCreate<P, T, std::void_t<decltype(std::declval<P &>().template create<T>())>> =
    std::is_same_v<decltype(std::declval<P &>().template create<T>()), std::unique_ptr<T>>;

} // namespace IoCDetail
