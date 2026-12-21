#include <CaliburnMicroQt/IoCBinding.h>
#include <QCoreApplication>
#include <QThread>

namespace IoCDetail {
struct BindingIdentity {
    explicit BindingIdentity(std::type_index type) : providerType(type) {}
    const std::type_index providerType;
};

namespace {
// 所有 Provider 类型共用一个活动身份，Provider 失效也不会提前解除占用。
std::weak_ptr<BindingIdentity> activeIdentity;

bool applicationThread()
{
    auto *app = QCoreApplication::instance();
    return app && QThread::currentThread() == app->thread();
}
}

Binding::Identity Binding::prepare(std::type_index type, bool hasProvider)
{
    if (!applicationThread()) throw std::logic_error("IoC binding requires the application thread");
    if (!hasProvider) throw std::invalid_argument("IoC provider must not be null");
    if (!activeIdentity.expired()) throw std::logic_error("An IoC provider is already bound");
    return std::make_shared<BindingIdentity>(type);
}

void Binding::publish(const Identity &identity) noexcept
{
    activeIdentity = identity;
}

Binding::~Binding() noexcept
{
    if (activeIdentity.lock() == m_identity) {
        activeIdentity.reset();
        m_clear(m_identity);
    }
}

Binding::Identity Binding::currentIdentity(std::type_index type, const InstanceRequest &request,
                                           InstanceOperation operation)
{
    // 错误线程不读取全局身份或模板静态存储。
    if (!applicationThread())
        throw InstanceError(InstanceErrorCode::CreationFailed, operation, request,
                            QStringLiteral("IoC 请求必须在应用线程执行"));
    auto identity = activeIdentity.lock();
    if (!identity)
        throw InstanceError(InstanceErrorCode::CreationFailed, operation, request,
                            QStringLiteral("IoC 尚未绑定或已经解绑"));
    if (identity->providerType != type)
        throw InstanceError(InstanceErrorCode::TypeMismatch, operation, request,
                            QStringLiteral("IoC Provider 类型不匹配，请求 %1，当前绑定 %2")
                                .arg(QString::fromUtf8(type.name()),
                                     QString::fromUtf8(identity->providerType.name())));
    return identity;
}
} // namespace IoCDetail
