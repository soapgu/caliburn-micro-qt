#pragma once

#include <memory>
#include <type_traits>
#include <utility>

namespace IoCDetail {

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
