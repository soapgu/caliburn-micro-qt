#pragma once

#include <CaliburnMicroQt/DialogResult.h>
#include <QFuture>
#include <QObject>
#include <QPointer>
#include <QPromise>
#include <memory>
#include <optional>

class DialogWindow;
class IWindowManager;
class QQmlEngine;
class QQuickItem;
class QQuickWindow;
class WindowConductor;
struct DialogOptions;

namespace WindowDetail {

inline constexpr auto ownerProperty = "_caliburnWindowManager";

// 一次弹窗请求。窗口和模型归服务的 QObject 父树，会话只负责协调其生命周期。
class DialogSession final : public QObject
{
    Q_OBJECT
public:
    explicit DialogSession(IWindowManager &service);
    ~DialogSession() override;

    QFuture<DialogResult> future() const { return m_promise.future(); }
    QObject *currentDialog() const;
    [[nodiscard]] bool prepare(std::unique_ptr<QObject> model, QObject *requester,
                               bool blocked, QQuickWindow *owner, const std::optional<QString> &context);
    void start(QQmlEngine *engine, const DialogOptions &options, const std::optional<QString> &context);
    void cancel();
    void resolve();

signals:
    void shown();
    void readyToFinish();

private:
    enum class State { Starting, Active, Closing, Finishing, Finished };
    bool reject(std::exception_ptr error);
    void createWindow(QQmlEngine *engine, const DialogOptions &options, const std::optional<QString> &context);
    void objectDestroyed();
    void complete(DialogResult result, bool restoreFocus);
    void finish(bool restoreFocus);
    void restoreFocusLater();

    IWindowManager &m_service;
    State m_state = State::Starting;
    QPromise<DialogResult> m_promise;
    QPointer<QObject> m_model;
    QPointer<QQuickWindow> m_owner;
    QPointer<QQuickItem> m_previousFocus;
    QPointer<DialogWindow> m_window;
    std::unique_ptr<WindowConductor> m_bridge;
    QList<QMetaObject::Connection> m_connections;
    DialogResult m_result;
    std::exception_ptr m_error;
    bool m_lifecycleStarted = false;
    bool m_closeAttempted = false;
    QString m_modelIdentity;
};

}
