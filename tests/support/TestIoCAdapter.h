#pragma once

#include "TestInstanceProvider.h"

inline auto makeIoCTestProvider(TestInjector injector)
{
    return std::make_shared<TestInstanceProvider>(std::move(injector));
}

struct IoCAdapter : ApplicationIoC<makeIoCTestProvider> {};
