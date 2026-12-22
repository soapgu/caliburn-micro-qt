#include <CaliburnMicroQt/IoC.h>
#include <CaliburnMicroQt/IoCBinding.h>
#include "../support/TestIoCAdapter.h"
#include <QtTest>
#include <thread>

std::shared_ptr<int> resolveMarkerFromOtherUnit();
std::shared_ptr<int> resolveFactoryMarkerFromOtherUnit();

namespace {
static_assert(std::is_final_v<IoC> && !std::is_default_constructible_v<IoC>);
static_assert(std::is_same_v<decltype(IoC::Get<int>()), std::shared_ptr<int>>);
static_assert(!std::is_copy_constructible_v<IoCDetail::Binding>);
static_assert(!std::is_move_constructible_v<IoCDetail::Binding>);
struct Value { int number = 7; };

std::shared_ptr<TestInstanceProvider> emptyProvider() noexcept { return {}; }

// 只声明签名，确保检查按请求独立进行，不要求 Provider 继承框架接口。
struct WindowOnly
{
    template<class T>
    std::enable_if_t<std::is_same_v<T, IWindowManager>, std::shared_ptr<T>> resolve();
};
struct CreateOnly
{
    template<class T> std::unique_ptr<T> create();
};
struct WrongOwnership
{
    template<class T> std::unique_ptr<T> resolve();
    template<class T> std::shared_ptr<T> create();
};

static_assert(IoCDetail::canResolve<WindowOnly, IWindowManager>);
static_assert(!IoCDetail::canResolve<WindowOnly, Value>);
static_assert(!IoCDetail::canCreate<WindowOnly, Value>);
static_assert(IoCDetail::canCreate<CreateOnly, Value>);
static_assert(!IoCDetail::canResolve<CreateOnly, Value>);
static_assert(!IoCDetail::canResolve<WrongOwnership, Value>);
static_assert(!IoCDetail::canCreate<WrongOwnership, Value>);

template<class Action> InstanceError errorOf(Action action)
{
    try { action(); } catch (const InstanceError &error) { return error; }
    throw std::logic_error("预期 InstanceError");
}
}
class IoCTests : public QObject
{
    Q_OBJECT
private slots:
    void applicationFactory() {
        auto provider = TestAppIoC::makeProvider();
        static_assert(std::is_same_v<decltype(provider), std::shared_ptr<InstanceProvider<TestInjector>>>);
        IoCDetail::Binding binding(provider);
        QCOMPARE(TestAppIoC::Get<int>(), provider->resolve<int>());
        QCOMPARE(resolveFactoryMarkerFromOtherUnit(), provider->resolve<int>());
        QCOMPARE(TestAppIoC::Create<Value>()->number, 7);
        using OtherIoC = ApplicationIoC<emptyProvider>;
        QCOMPARE(errorOf([] { OtherIoC::Get<int>(); }).code(), InstanceErrorCode::ProviderTypeMismatch);
    }

    void unboundRequests() {
        const auto error = errorOf([] { IoC::Create<Value>(); });
        QCOMPARE(error.code(), InstanceErrorCode::NotBound);
        QVERIFY(*error.what());
        QCOMPARE(errorOf([] { IoC::Get<Value>(); }).code(), InstanceErrorCode::NotBound);
    }
    void forwardingAndUnbinding() {
        TestInjector injector;
        const auto value = injector.marker;
        bool fail = false;
        injector.beforeCreate = [&] { if (fail) throw std::logic_error("原始依赖异常"); };
        auto provider = IoCAdapter::makeProvider(std::move(injector));
        std::shared_ptr<int> retained;
        {
            IoCDetail::Binding binding(provider);
            retained = IoC::Get<int>();
            QCOMPARE(retained, value);
            QCOMPARE(resolveMarkerFromOtherUnit(), value);
            QCOMPARE(retained, provider->resolve<int>());
            QVERIFY(!retained.owner_before(value) && !value.owner_before(retained));
            auto first = IoC::Create<Value>();
            static_assert(std::is_same_v<decltype(first), std::unique_ptr<Value>>);
            auto second = IoC::Create<Value>();
            QVERIFY(first && second && first.get() != second.get());
            QCOMPARE(first->number, 7);
            fail = true;
            try { IoC::Create<Value>(); QFAIL("构造异常必须传播"); }
            catch (const std::logic_error &error) {
                QCOMPARE(QString::fromUtf8(error.what()), QStringLiteral("原始依赖异常"));
            }
            fail = false;
            QVERIFY(IoC::Create<Value>());
        }
        QCOMPARE(retained, value);
        QCOMPARE(errorOf(resolveMarkerFromOtherUnit).code(), InstanceErrorCode::NotBound);
        QCOMPARE(errorOf([] { IoC::Get<int>(); }).code(), InstanceErrorCode::NotBound);
    }
    void providerTypeIsolation() {
        using OtherProvider = InstanceProvider<TestInjector>;
        using OtherIoC = TypedIoC<OtherProvider>;
        int calls = 0;
        TestInjector first, second;
        first.beforeCreate = second.beforeCreate = [&] { ++calls; };
        auto provider = std::make_shared<TestInstanceProvider>(first);
        auto other = std::make_shared<OtherProvider>(second);
        {
            IoCDetail::Binding binding(provider);
            // 即使另一类型是已安装类型的基类，也必须拒绝，不能调用后端。
            const auto get = errorOf([] { OtherIoC::Get<int>(); });
            const auto create = errorOf([] { OtherIoC::Create<Value>(); });
            QCOMPARE(get.code(), InstanceErrorCode::ProviderTypeMismatch);
            QVERIFY(QByteArray(get.what()).contains(typeid(TestInstanceProvider).name()));
            QVERIFY(QByteArray(get.what()).contains(typeid(OtherProvider).name()));
            QCOMPARE(create.code(), InstanceErrorCode::ProviderTypeMismatch);
            QVERIFY_THROWS_EXCEPTION(std::logic_error, IoCDetail::Binding{other});
            QCOMPARE(calls, 0);
            QCOMPARE(IoC::Get<int>(), first.marker);
        }
        IoCDetail::Binding next(other);
        QCOMPARE(errorOf([] { IoC::Get<int>(); }).code(), InstanceErrorCode::ProviderTypeMismatch);
        QCOMPARE(OtherIoC::Get<int>(), second.marker);
        QCOMPARE(calls, 2);
    }
    void expiredProviderAndConflict() {
        auto provider = std::make_shared<TestInstanceProvider>();
        auto other = std::make_shared<TestInstanceProvider>();
        {
            IoCDetail::Binding binding(provider);
            QVERIFY_THROWS_EXCEPTION(std::logic_error, IoCDetail::Binding{provider});
            QVERIFY_THROWS_EXCEPTION(std::logic_error, IoCDetail::Binding{other});
            provider.reset();
            QCOMPARE(errorOf([] { IoC::Get<Value>(); }).code(), InstanceErrorCode::ProviderExpired);
            QCOMPARE(errorOf([] { IoC::Create<Value>(); }).code(), InstanceErrorCode::ProviderExpired);
            QVERIFY_THROWS_EXCEPTION(std::logic_error, IoCDetail::Binding{other});
        }
        IoCDetail::Binding next(other);
        QCOMPARE(IoC::Get<int>(), other->resolve<int>());
    }
    void threadAndExceptionalScope() {
        auto provider = std::make_shared<TestInstanceProvider>();
        bool rejectedGet = false, rejectedCreate = false, rejectedBinding = false;
        {
            IoCDetail::Binding binding(provider);
            std::thread worker([&] {
                rejectedGet = errorOf([] { IoC::Get<Value>(); }).code() == InstanceErrorCode::WrongThread;
                rejectedCreate = errorOf([] { IoC::Create<Value>(); }).code() == InstanceErrorCode::WrongThread;
            });
            worker.join();
            QVERIFY(rejectedGet && rejectedCreate);
        }
        std::thread bindingWorker([&] {
            try { IoCDetail::Binding invalid(provider); }
            catch (const std::logic_error &) { rejectedBinding = true; }
        });
        bindingWorker.join();
        QVERIFY(rejectedBinding);
        try { IoCDetail::Binding binding(provider); throw std::runtime_error("scope"); }
        catch (const std::runtime_error &) {}
        QCOMPARE(errorOf([] { IoC::Get<Value>(); }).code(), InstanceErrorCode::NotBound);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, IoCDetail::Binding(std::shared_ptr<TestInstanceProvider>{}));
    }
};
QTEST_GUILESS_MAIN(IoCTests)
#include "tst_ioc.moc"
