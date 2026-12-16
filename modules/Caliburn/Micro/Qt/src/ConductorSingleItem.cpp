#include "FrameworkLog.h"
#include <CaliburnMicroQt/ConductorSingleItem.h>
#include <CaliburnMicroQt/ScreenExtensions.h>
#include <QQmlEngine>
#include <utility>

ConductorSingleItem::ConductorSingleItem(QObject *parent) : ConductorBaseWithActiveItem(parent) {}

QList<QObject *> ConductorSingleItem::getChildren() const
{
    return QList<QObject *>{activeItem()};
}

bool ConductorSingleItem::validateItemChange(QObject *item) const
{
    if (!item) return acceptsItem(nullptr);
    return canAdopt(item, "Conductor");
}

void ConductorSingleItem::adoptAndActivate(std::unique_ptr<QObject> item)
{
    if (!item) { activateItem(nullptr); return; }
    QQmlEngine::setObjectOwnership(item.get(), QQmlEngine::CppOwnership);
    // std::function 要求可复制捕获；共享的是所有权容器，接管时仍转出 unique_ptr。
    auto candidate = std::make_shared<std::unique_ptr<QObject>>(std::move(item));
    checkClose(getChildren(), [this, candidate](bool allowed) {
        auto owned = std::move(*candidate);
        auto *next = owned.get();
        if (!allowed) { onActivationProcessed(next, false); return; }
        takeOwnership(next);
        owned.release();
        changeActiveItem(next, true);
    });
}

void ConductorSingleItem::activateItem(QObject *item)
{
    if (!acceptsItem(item)) { onActivationProcessed(item, false); return; }
    qCDebug(FrameworkLog::conductor).noquote() << "Activation requested:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item);
    // 普通停用保留的对象可再次选择；新对象必须走 unique_ptr 入口。
    auto *child = qobject_cast<IChild *>(item);
    if (item && (!ownsItem(item) || (child && child->parentViewModel() != this))) {
        onActivationProcessed(item, false);
        return;
    }
    if (item && item == activeItem()) {
        if (isActive()) {
            ScreenExtensions::tryActivate(item);
            onActivationProcessed(item, true);
        }
        return;
    }
    QPointer<QObject> target = item;
    const bool hadTarget = item != nullptr;
    checkClose(getChildren(), [this, target, hadTarget](bool allowed) {
        if (hadTarget && !target) return;
        if (allowed) changeActiveItem(target.data(), true);
        else onActivationProcessed(target.data(), false);
    });
}

void ConductorSingleItem::deactivateItem(QObject *item, bool close)
{
    if (!acceptsItem(item)) return;
    qCDebug(FrameworkLog::conductor).noquote() << "Deactivation requested:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item) << "close:" << close;
    if (!item || item != activeItem()) return;
    QPointer<QObject> target = item;
    checkClose({item}, [this, target, close](bool allowed) {
        if (allowed && target) changeActiveItem(nullptr, close);
    });
}

void ConductorSingleItem::onActivate()
{
    ScreenExtensions::tryActivate(activeItem());
}

void ConductorSingleItem::onDeactivate(bool close)
{
    auto *previous = activeItem();
    ScreenExtensions::tryDeactivate(previous, close);
    if (close && previous) {
        setActiveItemCore(nullptr);
        setLogicalParent(previous, nullptr);
        emit activeItemChanged();
        retireItem(previous);
    }
}

void ConductorSingleItem::changeActiveItem(QObject *item, bool closePrevious)
{
    QPointer<QObject> previous = activeItem();
    ConductorBaseWithActiveItem::changeActiveItem(item, closePrevious);
    if (closePrevious && previous && previous != activeItem()) {
        setLogicalParent(previous, nullptr);
        retireItem(previous);
    }
}

void ConductorSingleItem::canClose(CloseCallback callback)
{
    checkClose(getChildren(), std::move(callback));
}
