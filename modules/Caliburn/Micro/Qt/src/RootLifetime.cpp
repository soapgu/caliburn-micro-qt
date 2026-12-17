#include "RootLifetime.h"
#include <CaliburnMicroQt/ScreenExtensions.h>
#include <QQmlEngine>
#include <utility>

namespace BootstrapDetail {

bool RootLifetime::beginDisplay() noexcept
{
    if (m_display != DisplayState::NotRequested) {
        failDisplay();
        return false;
    }
    m_display = DisplayState::Showing;
    return true;
}

bool RootLifetime::finishDisplay() noexcept
{
    // 激活钩子可能重入展示，外层成功不能覆盖内层失败。
    if (!isShowing()) return false;
    m_display = DisplayState::Shown;
    return true;
}

void RootLifetime::adopt(std::unique_ptr<QObject> model, QObject *context)
{
    m_model = std::move(model);
    if (auto *deactivator = qobject_cast<IDeactivate *>(m_model.get())) {
        m_closeConnection = deactivator->subscribeAttemptingDeactivation(context, [this](bool close) {
            if (close) m_closeAttempted = true;
        });
    }
    QQmlEngine::setObjectOwnership(m_model.get(), QQmlEngine::CppOwnership);
}

void RootLifetime::closeOnce()
{
    if (!m_model || m_closeAttempted) return;
    // 关闭钩子抛异常时也不重试，由 Bootstrapper 记录失败并继续清理。
    m_closeAttempted = true;
    ScreenExtensions::tryDeactivate(m_model.get(), true);
}

void RootLifetime::releaseModel() noexcept
{
    QObject::disconnect(m_closeConnection);
    m_model.reset();
}

}
