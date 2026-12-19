#pragma once

#include <CaliburnMicroQt/DialogResult.h>
#include <CaliburnMicroQt/DialogOptions.h>
#include <CaliburnMicroQt/WindowOptions.h>
#include <QObject>
#include <QtQmlIntegration/qqmlintegration.h>
#include <QFuture>
#include <QVariant>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>

class QQuickWindow;

// Future 只表达弹窗结果；可选接口的同步生命周期不变。
class IWindowManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Window service is created by the framework")
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QObject *currentDialog READ currentDialog NOTIFY currentDialogChanged)
public:
    using QObject::QObject;
    // 按值接管模型，失败也消耗所有权。擦除类型前保留 QML 所需的具体指针。
    template<class T>
    [[nodiscard]] bool showWindow(std::unique_ptr<T> model,
                                  const WindowOptions &options = {},
                                  const std::optional<QString> &context = std::nullopt)
    {
        static_assert(std::is_base_of_v<QObject, T>, "窗口模型必须继承 QObject");
        const auto typedModel = QVariant::fromValue(model.get());
        return showWindowCore(std::move(model), typedModel, options, context);
    }
    // 借用指针，仅供启动层诊断；资源释放后失效，调用者应使用 QPointer。
    virtual QQuickWindow *windowFor(QObject *viewModel) const = 0;
    virtual bool busy() const = 0;
    virtual QObject *currentDialog() const = 0;
    virtual QFuture<DialogResult> showDialogAsync(std::unique_ptr<QObject> viewModel,
                                                 QObject *requester,
                                                 const DialogOptions &options = {},
                                                 const std::optional<QString> &context = std::nullopt) = 0;
protected:
    [[nodiscard]] virtual bool showWindowCore(std::unique_ptr<QObject> model,
                                              const QVariant &typedModel,
                                              const WindowOptions &options,
                                              const std::optional<QString> &context) = 0;
signals:
    void primaryWindowClosed();
    // 仅供同步观察，长期使用须先转为 QPointer。
    void windowClosed(QObject *viewModel);
    void busyChanged();
    void currentDialogChanged();
};
