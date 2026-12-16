#include "FrameworkLog.h"
#include <CaliburnMicroQt/ConductorCollectionOneActiveBase.h>
#include <CaliburnMicroQt/ScreenExtensions.h>
#include <utility>

ConductorCollectionOneActiveBase::ConductorCollectionOneActiveBase(QObject *parent)
    : ConductorBaseWithActiveItem(parent) {}

ConductorCollectionOneActiveBase::~ConductorCollectionOneActiveBase()
{
    for (const auto &connection : std::as_const(m_destroyed))
        QObject::disconnect(connection);
}

QVariantList ConductorCollectionOneActiveBase::items() const
{
    QVariantList result;
    for (auto *item : m_items)
        result.append(QVariant::fromValue(item));
    return result;
}

bool ConductorCollectionOneActiveBase::validateItemChange(QObject *item) const
{
    return canAdopt(item, "Collection.OneActive");
}

void ConductorCollectionOneActiveBase::addMember(QObject *item)
{
    qCDebug(FrameworkLog::conductor).noquote() << "Adding collection member:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item);
    m_items.append(item);
    m_destroyed.insert(item, connect(item, &QObject::destroyed, this, [this, item] {
        memberDestroyed(item);
    }));
    setLogicalParent(item, this);
    emit itemsChanged();
}

void ConductorCollectionOneActiveBase::removeMember(QObject *item)
{
    if (!m_items.removeOne(item)) return;
    qCDebug(FrameworkLog::conductor).noquote() << "Removing collection member:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item);
    QObject::disconnect(m_destroyed.take(item));
    setLogicalParent(item, nullptr);
    emit itemsChanged();
    retireItem(item);
}

void ConductorCollectionOneActiveBase::adoptItem(std::unique_ptr<QObject> item, bool select)
{
    auto *next = item.get();
    takeOwnership(next);
    item.release();
    if (select) activateItem(next);
    else addMember(next);
}

void ConductorCollectionOneActiveBase::activateItem(QObject *item)
{
    if (!acceptsItem(item)) { onActivationProcessed(item, false); return; }
    qCDebug(FrameworkLog::conductor).noquote() << "Activation requested:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item);
    // 一步激活时已完成接管，稍后由 ensureItem 将新对象加入集合。
    if (item && !ownsItem(item)) {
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
    changeActiveItem(item, false);
}

void ConductorCollectionOneActiveBase::deactivateItem(QObject *item, bool close)
{
    if (!acceptsItem(item)) return;
    qCDebug(FrameworkLog::conductor).noquote() << "Deactivation requested:" << FrameworkLog::identity(this) << "item:" << FrameworkLog::identity(item) << "close:" << close;
    if (!item || !m_items.contains(item)) return;
    if (!close) { ScreenExtensions::tryDeactivate(item, false); return; }
    QPointer<QObject> target = item;
    checkClose({item}, [this, target](bool allowed) {
        if (!allowed || !target) return;
        if (!prepareCloseItem(target.data())) return;
        if (target) closeMember(target.data());
    });
}

QObject *ConductorCollectionOneActiveBase::determineNextItemToActivate(
        const QList<QObject *> &items, int lastIndex)
{
    const int previous = lastIndex - 1;
    if (previous == -1 && items.size() > 1) return items.at(1);
    if (previous > -1 && previous < items.size() - 1) return items.at(previous);
    return nullptr;
}

QObject *ConductorCollectionOneActiveBase::ensureItem(QObject *item)
{
    if (!item)
        item = determineNextItemToActivate(m_items, activeItem() ? m_items.indexOf(activeItem()) : 0);
    else if (!m_items.contains(item))
        addMember(item);
    return ConductorBase::ensureItem(item);
}

bool ConductorCollectionOneActiveBase::closeMember(QObject *item)
{
    if (!item) return false;
    if (item == activeItem())
        changeActiveItem(determineNextItemToActivate(m_items, m_items.indexOf(item)), true);
    else
        ScreenExtensions::tryDeactivate(item, true);
    // CM 在关闭与选择通知完成后才移除旧项并清空它的逻辑 Parent。
    removeMember(item);
    return true;
}

void ConductorCollectionOneActiveBase::memberDestroyed(QObject *identity)
{
    qCDebug(FrameworkLog::conductor).noquote() << "Destroyed collection member removed:" << FrameworkLog::identity(this)
                                            << "address:" << static_cast<const void *>(identity);
    m_destroyed.remove(identity);
    m_items.removeOne(identity);
    emit itemsChanged();
    // 当前项销毁由公共基类清空并通知，不自动导航。
}

void ConductorCollectionOneActiveBase::canClose(CloseCallback callback)
{
    checkCloseResult(m_items, [this, callback = std::move(callback)](bool allowed, const auto &closable) {
        if (!allowed && !closable.isEmpty()) {
            auto remaining = closable;
            if (remaining.contains(activeItem())) {
                auto candidates = m_items;
                auto *next = activeItem();
                do {
                    auto *previous = next;
                    next = determineNextItemToActivate(candidates, candidates.indexOf(previous));
                    candidates.removeOne(previous);
                } while (remaining.contains(next));
                auto *previous = activeItem();
                changeActiveItem(next, true);
                removeMember(previous);
                remaining.removeOne(previous);
            }
            for (auto *item : remaining)
                ScreenExtensions::tryDeactivate(item, true);
            for (auto *item : remaining)
                removeMember(item);
        }
        callback(allowed);
    });
}

void ConductorCollectionOneActiveBase::onActivate()
{
    ScreenExtensions::tryActivate(activeItem());
}

void ConductorCollectionOneActiveBase::onDeactivate(bool close)
{
    if (!close) {
        ScreenExtensions::tryDeactivate(activeItem(), false);
        return;
    }
    for (auto *item : std::as_const(m_items))
        ScreenExtensions::tryDeactivate(item, true);
    // 关闭钩子完成后一次提交空集合和空选择，通知期间始终保持成员不变式。
    const auto closed = m_items;
    const bool hadActiveItem = activeItem() != nullptr;
    setActiveItemCore(nullptr);
    for (const auto &connection : std::as_const(m_destroyed))
        QObject::disconnect(connection);
    m_destroyed.clear();
    m_items.clear();
    for (auto *item : closed) setLogicalParent(item, nullptr);
    if (hadActiveItem) emit activeItemChanged();
    if (!closed.isEmpty()) emit itemsChanged();
    for (auto *item : closed) retireItem(item);
}
