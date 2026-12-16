#include <CaliburnMicroQt/Conductor.h>
#include "ViewHostState.h"
#include "ViewModelLifetime.h"
#include <QtTest>
#include <memory>

// 模拟 View 的子对象在析构中仍读取 VM，验证整个 View 子树都先于 VM 释放。
class ViewChildProbe final : public QObject
{
public:
    ViewChildProbe(QObject *view, QObject *model, bool &alive)
        : QObject(view), model(model), alive(alive) {}
    ~ViewChildProbe() override { alive = bool(model); }
private:
    QPointer<QObject> model;
    bool &alive;
};

class ViewModelLifetimeTests : public QObject
{
    Q_OBJECT
private slots:
    void rawSelectionRequiresOwnership_data()
    {
        QTest::addColumn<bool>("collection");
        QTest::newRow("single") << false;
        QTest::newRow("collection") << true;
    }

    void rawSelectionRequiresOwnership()
    {
        QFETCH(bool, collection);
        Conductor<> single, original;
        Conductor<>::Collection::OneActive pages;
        ConductorBaseWithActiveItem *owner = &single;
        if (collection) owner = &pages;

        // 旧成员已关闭但仍在父树中，等待延迟删除。
        if (collection) pages.activateItem(std::make_unique<QObject>());
        else single.activateItem(std::make_unique<QObject>());
        QPointer<QObject> retiring = owner->activeItem();
        owner->deactivateItem(retiring, true);
        QVERIFY(retiring && retiring->parent() == owner && ViewModelLifetime::isRetiring(retiring));

        // 保留一个活动页面，拒绝请求时不能触发切换或关闭。
        if (collection) pages.activateItem(std::make_unique<ScreenViewModel>());
        else single.activateItem(std::make_unique<ScreenViewModel>());
        owner->activate();
        auto *current = qobject_cast<ScreenViewModel *>(owner->activeItem());
        QVERIFY(current && current->isActive());
        QSignalSpy processed(owner, &ConductorBase::activationProcessed);
        QSignalSpy changed(owner, &ConductorBaseWithActiveItem::activeItemChanged);
        QSignalSpy items(&pages, &ConductorCollectionOneActiveBase::itemsChanged);

        QObject plain(owner);
        ScreenViewModel screen(owner);
        original.activateItem(std::make_unique<QObject>());
        auto *foreign = original.activeItem();
        foreign->setParent(owner); // 改变 QObject 父对象不会转移接管记录。
        auto *api = qobject_cast<IConductor *>(owner);
        QVERIFY(api);
        for (auto *candidate : QList<QObject *>{&plain, &screen, foreign, retiring.data()}) {
            api->activateItem(candidate);
            QCOMPARE(processed.count(), 1);
            const auto result = processed.takeFirst();
            QCOMPARE(result.at(0).value<QObject *>(), candidate);
            QCOMPARE(result.at(1).toBool(), false);
            QCOMPARE(owner->activeItem(), current);
            QVERIFY(current->isActive());
            QCOMPARE(owner->getChildren(), QList<QObject *>{current});
            QCOMPARE(changed.count(), 0);
            QCOMPARE(items.count(), 0);
        }
        QVERIFY(!ViewModelLifetime::find(&plain));
        QVERIFY(!ViewModelLifetime::find(&screen));
        QVERIFY(!screen.isInitialized() && !screen.parentViewModel());
    }

    void registeredCandidateKeepsCallerOwnership()
    {
        Conductor<> original, single;
        Conductor<>::Collection::OneActive pages;
        auto candidate = std::make_unique<QObject>();
        // 模拟已登记、当前没有 QObject 父对象的候选，避免构造重复的拥有指针。
        ViewModelLifetime::get(candidate.get())->watchOwner(&original);
        auto *raw = candidate.get();
        QTest::ignoreMessage(QtWarningMsg, "Conductor: cannot adopt an already managed or retiring item");
        single.activateItem(std::move(candidate));
        QCOMPARE(candidate.get(), raw);
        QVERIFY(!single.activeItem());
        QTest::ignoreMessage(QtWarningMsg, "Collection.OneActive: cannot adopt an already managed or retiring item");
        QVERIFY(!pages.addItem(std::move(candidate)));
        QCOMPARE(candidate.get(), raw);
        QVERIFY(!candidate->parent() && pages.items().isEmpty());
    }

    void multipleViewsAndEarlyOwnerDestruction_data()
    {
        QTest::addColumn<bool>("collection");
        QTest::addColumn<bool>("destroyOwner");
        QTest::newRow("single-close") << false << false;
        QTest::newRow("collection-close") << true << false;
        QTest::newRow("single-destroy") << false << true;
        QTest::newRow("collection-destroy") << true << true;
    }

    void multipleViewsAndEarlyOwnerDestruction()
    {
        QFETCH(bool, collection);
        QFETCH(bool, destroyOwner);
        std::unique_ptr<ConductorBaseWithActiveItem> owner;
        if (collection) {
            auto c = std::make_unique<Conductor<>::Collection::OneActive>();
            c->activateItem(std::make_unique<QObject>());
            owner = std::move(c);
        } else {
            auto c = std::make_unique<Conductor<>>();
            c->activateItem(std::make_unique<QObject>());
            owner = std::move(c);
        }
        owner->activate();
        QPointer<QObject> model = owner->activeItem();
        QSignalSpy destroyed(model, &QObject::destroyed);
        ViewHostState firstHost, secondHost;
        firstHost.setModel(model);
        secondHost.setModel(model);
        auto firstView = std::make_unique<QObject>();
        auto secondView = std::make_unique<QObject>();
        bool firstChildSawModel = false, secondChildSawModel = false;
        new ViewChildProbe(firstView.get(), model, firstChildSawModel);
        new ViewChildProbe(secondView.get(), model, secondChildSawModel);
        firstHost.retainView(firstView.get());
        secondHost.retainView(secondView.get());
        if (destroyOwner) owner.reset();
        else owner->deactivate(true);
        QVERIFY(model && !model->parent());
        QVERIFY(!firstHost.model() && !secondHost.model());
        firstHost.setModel(model); // 待回收对象不能被重新装配。
        QVERIFY(!firstHost.model());
        if (owner) {
            owner->activateItem(model.data());
            QVERIFY(!owner->activeItem());
            owner.reset();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(model);
        firstView.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(model && firstChildSawModel);
        secondView.reset();
        QVERIFY(model && secondChildSawModel);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!model);
        QCOMPARE(destroyed.count(), 1);
    }

    void closingInactiveMemberReleasesItsIndependentView()
    {
        Conductor<>::Collection::OneActive c;
        c.activateItem(std::make_unique<QObject>());
        QPointer<QObject> old = c.activeItem();
        ViewHostState host;
        host.setModel(old);
        auto view = std::make_unique<QObject>();
        host.retainView(view.get());
        c.activateItem(std::make_unique<QObject>());
        auto *current = c.activeItem();
        c.closeItem(old);
        QCOMPARE(c.activeItem(), current);
        QCOMPARE(c.items(), QList<QObject *>{current});
        QVERIFY(!host.model());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(old);
        view.reset();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!old);
        QCOMPARE(c.activeItem(), current);
    }
};

QTEST_GUILESS_MAIN(ViewModelLifetimeTests)
#include "tst_viewmodellifetime.moc"
