#pragma once

#include <QObject>
#include <functional>

// 窗口服务自身实现的退出能力；所有方法在服务所属线程调用。
// 接入 Bootstrapper 的窗口服务必须实现该接口。
class IWindowManagerLifecycle
{
public:
    virtual ~IWindowManagerLifecycle() = default;
    // 结束在途弹窗、解除交互关联、停用主模型，保留普通 View 和模型供退出钩子访问。
    virtual void prepareForShutdown() = 0;
    // 释放窗口、View、引擎及接管的普通窗口模型，解除模型对窗口服务的持有。
    // 允许重复清理，不重复执行已尝试的关闭生命周期。
    virtual void releaseWindows() = 0;
    // 同线程通知，绑定 context 寿命，返回可主动断开的连接。
    // 空 context、空回调或跨线程 context 返回无效连接。
    // 回调不得抛异常、销毁服务或重入清理。
    virtual QMetaObject::Connection subscribeWindowCleanupFailed(
            QObject *context, std::function<void()> callback) = 0;
};

Q_DECLARE_INTERFACE(IWindowManagerLifecycle, "Caliburn.Micro.Qt.IWindowManagerLifecycle/1.0")
