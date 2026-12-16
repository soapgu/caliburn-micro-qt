#include "FrameworkLog.h"
#include "ViewModelLifetime.h"
#include <QQmlEngine>
#include <CaliburnMicroQt/ConductorBase.h>
#include <CaliburnMicroQt/DefaultCloseStrategy.h>
#include <CaliburnMicroQt/IActivate.h>
#include <utility>

ConductorBase::ConductorBase(QObject *parent) : ScreenViewModel(parent) {}

bool ConductorBase::canAdopt(QObject *item, const char *source) const
{
    if (!item || !acceptsItem(item)) return false;
    if (item->parent() || item->thread() != thread()) {
        qCWarning(FrameworkLog::conductor, "%s: adopted item must have no QObject parent and belong to the conductor thread", source);
        return false;
    }
    // 接管自身或祖先会在 QObject 父树中形成环。
    for (const QObject *ancestor = this; ancestor; ancestor = ancestor->parent()) {
        if (ancestor == item) {
            qCWarning(FrameworkLog::conductor, "%s: cannot adopt itself or an ancestor", source);
            return false;
        }
    }
    // 等待 View 释放的成员可能已脱离父树，仍不能再次接管。
    if (ViewModelLifetime::find(item)) {
        qCWarning(FrameworkLog::conductor, "%s: cannot adopt an already managed or retiring item", source);
        return false;
    }
    if (auto *activator = qobject_cast<IActivate *>(item); activator && activator->isActive()) {
        qCWarning(FrameworkLog::conductor, "%s: cannot adopt an active item", source);
        return false;
    }
    if (hasLogicalParent(item)) {
        qCWarning(FrameworkLog::conductor, "%s: cannot adopt an item with a logical parent", source);
        return false;
    }
    return true;
}

bool ConductorBase::ownsItem(QObject *item) const
{
    if (!item || item->parent() != this) return false;
    const auto *lifetime = ViewModelLifetime::find(item);
    return lifetime && lifetime->isOwnedBy(this);
}

void ConductorBase::takeOwnership(QObject *item)
{
    item->setParent(this);
    QQmlEngine::setObjectOwnership(item, QQmlEngine::CppOwnership);
    ViewModelLifetime::get(item)->watchOwner(this);
}

void ConductorBase::retireItem(QObject *item)
{
    if (item) ViewModelLifetime::get(item)->retire();
}

std::shared_ptr<ICloseStrategy> ConductorBase::closeStrategy() const
{
    if (!m_closeStrategy)
        m_closeStrategy = std::make_shared<DefaultCloseStrategy>();
    return m_closeStrategy;
}

void ConductorBase::setCloseStrategy(std::shared_ptr<ICloseStrategy> strategy)
{
    m_closeStrategy = std::move(strategy);
}

void ConductorBase::checkClose(const QList<QObject *> &items, CloseCallback continuation)
{
    checkCloseResult(items, [continuation = std::move(continuation)](bool allowed, const auto &) {
        continuation(allowed);
    });
}

void ConductorBase::checkCloseResult(const QList<QObject *> &items, CloseStrategyCallback continuation)
{
    qCDebug(FrameworkLog::conductor).noquote() << "Checking close permission:" << FrameworkLog::identity(this) << "items:" << items.size();
    const auto identity = FrameworkLog::identity(this);
    auto strategy = closeStrategy();
    QPointer<ConductorBase> owner = this;
    strategy->executeWithResult(items, [owner, identity, continuation = std::move(continuation)](bool allowed, const auto &closable) mutable {
        auto complete = std::move(continuation);
        if (!owner) {
            qCDebug(FrameworkLog::conductor).noquote() << "Close result discarded; conductor destroyed:" << identity;
            return;
        }
        qCInfo(FrameworkLog::conductor).noquote() << "Close permission resolved:" << identity << "allowed:" << allowed << "closable items:" << closable.size();
        complete(allowed, closable);
    });
}

QObject *ConductorBase::ensureItem(QObject *item)
{
    if (auto *child = qobject_cast<IChild *>(item); child && child->parentViewModel() != this)
        setLogicalParent(item, this);
    return item;
}

bool ConductorBase::hasLogicalParent(QObject *item)
{
    auto *child = qobject_cast<IChild *>(item);
    return child && child->parentViewModel();
}

void ConductorBase::setLogicalParent(QObject *item, QObject *parent)
{
    if (auto *child = qobject_cast<IChild *>(item))
        child->setParentViewModel(parent);
}

void ConductorBase::onActivationProcessed(QObject *item, bool success)
{
    qCDebug(FrameworkLog::conductor).noquote() << "Activation processed:" << FrameworkLog::identity(this)
                                            << "item:" << FrameworkLog::identity(item) << "success:" << success;
    if (item)
        emit activationProcessed(item, success);
}
