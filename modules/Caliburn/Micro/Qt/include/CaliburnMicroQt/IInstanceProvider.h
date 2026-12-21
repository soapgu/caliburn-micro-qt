#pragma once

#include <memory>

class IWindowManager;

// Bootstrapper 只依赖固定窗口服务契约；任意类型的创建由模板层负责。
class IInstanceProvider
{
public:
    virtual ~IInstanceProvider() = default;
    virtual std::shared_ptr<IWindowManager> windowManager() = 0;
};
