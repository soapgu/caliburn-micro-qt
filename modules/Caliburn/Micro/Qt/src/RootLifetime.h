#pragma once

#include <QObject>
#include <memory>

namespace BootstrapDetail {

// 每次启动只有一次展示机会。展示失败仍持有已接管的根，直到窗口解除借用。
class RootLifetime final
{
public:
    RootLifetime() = default;
    Q_DISABLE_COPY_MOVE(RootLifetime)

    [[nodiscard]] bool beginDisplay() noexcept;
    bool isShowing() const noexcept { return m_display == DisplayState::Showing; }
    void failDisplay() noexcept { m_display = DisplayState::Failed; }
    [[nodiscard]] bool finishDisplay() noexcept;
    bool displaySucceeded() const noexcept { return m_display == DisplayState::Shown; }

    void adopt(std::unique_ptr<QObject> model, QObject *context);
    QObject *model() const noexcept { return m_model.get(); }
    void closeOnce();
    void releaseModel() noexcept;

private:
    enum class DisplayState { NotRequested, Showing, Shown, Failed };
    DisplayState m_display = DisplayState::NotRequested;
    std::unique_ptr<QObject> m_model;
    QMetaObject::Connection m_closeConnection;
    bool m_closeAttempted = false;
};

}
