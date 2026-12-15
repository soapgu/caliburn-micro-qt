#pragma once

#include <QObject>
#include <QPointer>
#include <memory>

class QQmlApplicationEngine;
class QQuickWindow;
class WindowConductor;
struct WindowOptions;

namespace WindowDetail {

// 普通窗口独占引擎和桥接，模型由调用方持有。销毁本对象即释放窗口资源。
class ManagedWindow final : public QObject
{
    Q_OBJECT
public:
    explicit ManagedWindow(QObject *model);
    ~ManagedWindow() override;

    QObject *model() const { return m_model.data(); }
    QQuickWindow *window() const;
    bool isClosed() const { return m_closed; }

    [[nodiscard]] bool create(const QVariant &viewModel, const WindowOptions &options, const QUrl &url);
    [[nodiscard]] bool activateAndShow(const WindowOptions &options);
    void detach();

signals:
    void closed();
    void releaseRequested();
    void cleanupFailed();

private:
    void onClosed();
    void closeModel() noexcept;

    QPointer<QObject> m_model;
    QPointer<QQuickWindow> m_window;
    std::unique_ptr<QQmlApplicationEngine> m_engine;
    std::unique_ptr<WindowConductor> m_bridge;
    bool m_closed = false;
    bool m_lifecycleStarted = false;
    bool m_closeAttempted = false;
};

}
