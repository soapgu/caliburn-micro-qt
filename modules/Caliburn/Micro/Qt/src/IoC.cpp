#include <CaliburnMicroQt/IoCBinding.h>
#include <QCoreApplication>
#include <QThread>

namespace IoCDetail {
namespace {
const Binding *activeBinding = nullptr;

bool applicationThread()
{
    auto *app = QCoreApplication::instance();
    return app && QThread::currentThread() == app->thread();
}
}

void Binding::activate()
{
    if (!applicationThread()) throw std::logic_error("IoC binding requires the application thread");
    if (activeBinding) throw std::logic_error("An IoC provider is already bound");
    activeBinding = this;
}

Binding::~Binding() noexcept
{
    if (activeBinding == this)
        activeBinding = nullptr;
}

const Binding &Binding::active()
{
    if (!applicationThread())
        throw InstanceError(InstanceErrorCode::WrongThread, "IoC 请求必须在应用线程执行");
    if (!activeBinding)
        throw InstanceError(InstanceErrorCode::NotBound, "IoC 尚未绑定或已经解绑");
    return *activeBinding;
}
} // namespace IoCDetail
