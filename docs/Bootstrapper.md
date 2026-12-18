# Bootstrapper 与应用启动

> A1 框架增量已实现（2026-11-13）：configure 成功后、窗口服务解析前绑定同一个 Provider；框架根和工厂清理后按身份解绑。根持有和 Provider 独占返回统一默认 unique_ptr。没有新增退出钩子，应用辅助对象沿用现有成员释放方式。应用生产路径迁移尚待应用阶段，详见 [A1 框架 IoC 设计](A1框架IoC设计.md)。

框架提供纯 C++ 的 `BootstrapperBase`，应用派生 `AppBootstrapper`。它不向 QML 注册类型，不依赖 Boost.Ext.DI，不创建 QGuiApplication。应用先创建 QGuiApplication，再创建 Bootstrapper，在主线程调用一次 `run()`；应用对象必须比 Bootstrapper 活得更久。

## 命名约定与迁移

`BootstrapperBase` 的所有普通成员方法采用 Qt 风格 camelCase，与 Caliburn.Micro 保持概念对应；不要求与 C# 原版的方法拼写一致。类名继续使用 PascalCase。A1 规划的独立全局门面 `TypedIoC<Provider>::Get/Create` 使用本次确认的 CM 风格拼写，不改 Bootstrapper 或 Provider 的方法名称。

本次改名属于破坏性接口变更，旧名称已移除，不提供兼容别名。使用方需同步修改调用点及派生类的 `override` 声明、定义，然后重新编译框架和应用；方法签名、访问级别和生命周期行为保持不变。

| 旧名称 | 当前名称 |
| --- | --- |
| `Run()` | `run()` |
| `Configure()` | `configure()` |
| `OnStartup()` | `onStartup()` |
| `OnExit()` | `onExit()` |
| `RegisterRootFactory<T>()` | `registerRootFactory<T>()` |
| `DisplayRootViewFor<T>()` | `displayRootViewFor<T>()` |

私有辅助方法也统一改为 camelCase。历史验收、计划和评估文档保留当时的名称，当前接口以本页及头文件为准。

## 应用入口与扩展点

```cpp
int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    AppBootstrapper bootstrapper(app);
    return bootstrapper.run();
}
```

静态模块的 Q_IMPORT_QML_PLUGIN 仍放在入口，链接要求保持不变。

| 接口 | 契约 |
| --- | --- |
| `int run()` | 编排配置、启动、事件循环和清理。同一实例只能调用一次；重复调用返回 1，不重复执行退出钩子。 |
| `bool configure()` | 应用设置样式、登记业务 View 映射和根工厂；返回 false 则停止启动，不自动冻结注册表。成功后由 Bootstrapper 显式冻结，再进入 onStartup。 |
| `void onStartup()` | 默认空实现的虚方法；在 configure 成功并冻结映射后调用。应用显示根窗口，显示失败、重复显示或未显示均判定启动失败。 |
| `void onExit()` | 默认空实现的虚方法。正常退出在 aboutToQuit 中、根关闭之后调用；失败清理补调。最多调用一次，成功展示后的根 VM 与 View 在钩子中仍存活；展示失败的部分窗口资源已经回收，须兼容部分初始化。 |
| `bool setInstanceProvider(std::shared_ptr<IInstanceProvider> provider)` | 仅 configure 阶段设置一次，拒绝空指针；登记不解析，配置成功后解析窗口服务。 |
| `bool registerRootFactory<T>(std::function<std::unique_ptr<T>(std::shared_ptr<IWindowManager>)> factory)` | 只允许在 configure 中登记，每个类型只能登记一次；拒绝空工厂，登记时不创建对象。工厂统一接收框架窗口服务并返回 unique_ptr<T>。 |
| `bool displayRootViewFor<T>(RootViewOptions options = {}, const std::optional<QString>& context = std::nullopt)` | 只允许在 onStartup 中调用；每个 Bootstrapper 只允许一次显示尝试，T 必须继承 QObject。context 独立选择根 View；RootViewOptions.window 只传递展示配置，根角色固定为 Primary。 |

示例 AppBootstrapper::configure 设置 Basic 样式，配置 `qrc:/qt/qml/CaliburnExample/` 搜索根，使 Shell/Home/Detail 通过约定定位，并用 `[](std::shared_ptr<IWindowManager> windows) { return buildShell(std::move(windows)); }` 提供 Shell 工厂。onStartup 只调用 `displayRootViewFor<ShellViewModel>()`。当前装配通过 Home/Detail 工厂和共享服务构造 Shell，显示时可省略选项，也可显式调用 `displayRootViewFor<ShellViewModel>(RootViewOptions{})`，行为相同。

## 工厂与所有权

应用必须在 `configure()` 中调用 `registerRootFactory<T>()` 显式登记根工厂。Bootstrapper 按 `T::staticMetaObject` 查找工厂，登记类型与请求类型必须一致。即使安装了 Provider，缺少工厂也会导致启动失败。应用可以在工厂内调用具体 Provider 的 `create<T>()`，并使用传入的同一窗口服务装配依赖。

工厂返回 `std::unique_ptr<T>`，根对象须位于应用主线程且没有 QObject 父对象。Bootstrapper 校验后交给私有组件 `BootstrapDetail::RootLifetime` 独占持有。该组件设置 `CppOwnership`，在根对象实现 `IDeactivate` 时订阅关闭尝试，负责退出时的关闭兜底和最终释放。窗口服务借用根 VM，自行管理窗口、引擎和桥接。正常关窗时，默认服务的 `ManagedWindow` 负责停用模型。

`displayRootViewFor<T>()` 以具体的 `T*` 构造 QVariant，满足 QML 的 `required property` 类型要求。Bootstrapper 把展示配置和独立的 context 传给 `IWindowManager::showWindow()`，窗口角色固定为 `Primary`。

根展示状态从 `NotRequested` 开始，在调用工厂前进入 `Showing`，完整成功后进入 `Shown`。创建或展示失败、抛异常、重复调用和重入调用都会使展示进入 `Failed`，外层调用不能恢复成功状态。工厂重入时仍接管外层工厂返回的合格根对象，但跳过窗口创建。激活时重入或首次成功后重复展示时，已有窗口仍由服务统一释放。

## 可选实例提供器

应用可在 configure 中安装自己的 Provider。非模板 IInstanceProvider 只要求 windowManager()；通用 InstanceProvider<Injector> 通过模板方法直接创建对象，框架不依赖具体 DI 库。

```cpp
bool AppBootstrapper::configure()
{
    if (!ViewLocator::registerView<ShellViewModel>(
            QUrl("qrc:/myapp/views/ShellView.qml"))) return false;
    auto provider = createApplicationProvider();
    if (!setInstanceProvider(provider)) return false;
    return registerRootFactory<ShellViewModel>(
        [provider](std::shared_ptr<IWindowManager>) {
            return provider->create<ShellViewModel>();
        });
}

void AppBootstrapper::onStartup()
{
    (void)displayRootViewFor<ShellViewModel>();
}
```

createApplicationProvider 是应用组合函数，返回具体 Provider。所有根模型均须登记显式工厂，不再通过非模板基类自动创建根模型。根工厂须复用同一窗口服务；应用补齐视图映射或搜索根，静态 QML 插件按原方式导入。

setInstanceProvider 仅允许配置阶段调用一次，拒绝空值；设置期间不解析且不绑定全局入口，configure 失败也不解析或绑定。configure 成功后先绑定 IoC，再解析服务；根工厂执行时 IoC 已可用。活动绑定不允许第二个 Bootstrapper 覆盖，失败实例不能解除其他实例的绑定。窗口服务须无 QObject parent、属于应用线程，并自身实现 IWindowManagerLifecycle。两个接口属于同一服务对象，通过 qobject_cast 查询生命周期能力，不另行解析第二个清理对象。

配置完成后解析窗口服务，验证失败不回退默认服务。线程检查通过且具有生命周期能力的候选会纳入失败清理，包括 parent 或订阅验证失败。线程错误或能力缺失的服务不调用其清理接口。应用适配器应返回尚未投入使用的服务，管理不合格资源的原有所有权和线程销毁责任。

Bootstrapper 持有 shared_ptr<IWindowManager>，生命周期指针仅借用。清理失败通过 subscribeWindowCleanupFailed 订阅，关闭通知通过 IWindowManager::windowClosed 订阅；最终退出时断开连接；不再创建和替换临时默认服务。服务设置 CppOwnership，且不与 QObject parent 同时拥有。

根对象使用默认 unique_ptr 所有权；调用方不得主动删除或重设其 QObject parent。退出先结束窗口借用，再释放根和工厂，最后断开服务连接、按绑定身份解绑 IoC，再释放服务及提供器的框架引用。应用若另持共享引用，其销毁时间由应用决定，但 run 返回前窗口仍被显式释放。

本机接入验证见 [Bootstrapper 提供器接入验收记录](验收/Bootstrapper提供器接入验收记录.md)。

## 自动关联与独立窗口展示

WindowManager::showWindow 创建根 QQuickWindow 后自行登记所属窗口，并显式显示窗口，不修改业务内容树；服务按需创建独立的 ApplicationModal 窗口。ShellView 不需要声明弹窗宿主，ShellViewModel 不需要暴露窗口服务。ViewLocator 自动提供框架搜索根，内置确认视图通过约定定位；应用可配置业务搜索根并部署同名视图，或显式登记覆盖。

不经过 Bootstrapper 时，同样通过 showWindow 显示借用 VM 的普通窗口，再展示弹窗。attachToWindow / detachFromWindow 是 WindowManager 私有的内部关联机制，不再支持外部 QML 窗口手动接入。Bootstrapper 的根工厂统一接收框架窗口服务。

根 View 创建和绑定先于根模型激活。激活前窗口服务建立所属窗口、引擎、关闭桥接和窗口弱关联，因此根激活钩子可以直接 tryClose，或使用注入的 IWindowManager 打开确认弹窗。已有所属窗口或重复 Screen 关联时在创建和激活前拒绝；加载失败不激活，激活异常释放 View 并执行一次关闭收尾。

## 多窗口退出编排

`run()` 暂时关闭 `quitOnLastWindowClosed`，结束后恢复原值。辅助窗独立关闭不会退出应用。主窗守卫拒绝关闭时，所有仍打开的窗口保持运行。

主窗成功关闭后，窗口服务取消在途弹窗并发送 `windowClosed(根 VM)`。Bootstrapper 将退出操作排入主线程队列，在 `Running` 阶段调用 `exit(0)`。这样既能处理启动期间发起的关闭请求，也能避免 `quit()` 再次向辅助窗发送可被拦截的关闭事件。辅助窗守卫不参与这次退出决定。

执行 `onExit()` 时，主窗和仍未独立关闭的辅助窗保留各自的 View 和引擎。事件循环返回后，默认窗口服务在 `releaseWindows()` 中先释放辅助窗，再释放主窗。随后 Bootstrapper 释放根 VM。

启动失败或外部 quit/exit 时，框架也会清理所有窗口。辅助 VM 由应用持有，须活到窗口服务释放其 View。多屏示例由派生 AppBootstrapper 持有辅助 VM，run 返回前框架已释放窗口。根窗口成功展示且仍存在时，onExit 可以访问根 VM 和 View。若装配或激活失败，窗口服务可能已回收 View。

## 启动与退出顺序

| 运行阶段 | 行为 |
| --- | --- |
| `Ready` | 在应用主线程首次调用 `run()`。通过校验后暂时关闭 `quitOnLastWindowClosed`。 |
| `Configuring` | 调用 `configure()`。仅此时允许安装 Provider 和登记根工厂。配置失败不绑定 IoC，也不自动冻结视图映射。 |
| `ResolvingServices` | 配置成功返回后立即结束登记。已安装 Provider 时先绑定 IoC，再解析窗口服务。否则创建默认服务。校验服务、订阅通知后冻结 ViewLocator。 |
| `Starting` | 调用 `onStartup()`。必须成功展示一次根窗口，并正常返回。 |
| `Running` | 进入事件循环。仅处于此阶段的实例响应 `aboutToQuit`，执行退出准备，保留普通窗口及 View。 |
| `Stopping` | 事件循环返回或启动失败后进入最终清理，补齐退出准备并释放资源。 |
| `Stopped` | 清理完成。再次调用 `run()` 返回 1，析构不重复清理。 |

`prepareExit()` 先调用窗口服务的 `prepareForShutdown()` 停用桥接并结束在途弹窗，再兜底关闭根，最后通知应用 `onExit()`。`aboutToQuit` 和最终清理都会准备窗口，默认服务的 `releaseWindows()` 内部也会准备窗口。自定义服务应支持重复准备。根关闭与退出通知分别防重，业务已经调用 `deactivate(true)` 或关闭钩子抛异常时，框架不会再次尝试关闭。

`shutdown()` 在最终清理时调用 `releaseResources()`。先显式释放窗口和 View，再断开根停用订阅、删除根 VM、清空工厂。根与工厂析构期间 IoC 绑定仍然有效。随后断开服务订阅，清空借用的生命周期指针，按身份解绑 IoC，依次释放框架持有的窗口服务和 Provider。`run()` 通过 `qScopeGuard` 在返回前恢复 Qt 原退出策略，包括原值为 false 的情况。

启动失败也会补调 `onExit()`，基类析构只负责兜底清理。窗口准备、根关闭、退出通知及窗口释放分别捕获异常，单步失败后继续清理。自定义服务须在释放时解除所有模型借用，即使抛异常也不能继续持有根 VM 的裸指针。

配置失败、缺少工厂、空对象、工厂或启动异常、缺少映射、QML 加载失败及根对象不是窗口都打印诊断并返回 1。正常退出保留 Qt 事件循环退出码；如果原退出码为 0 但清理失败，返回 1。

Bootstrapper 保留一个根 VM，窗口服务支持一个主窗和多个辅助窗。仅支持本地或 qrc QML 和同步生命周期；远程 QML、异步生命周期和运行时模块加载不在范围内。

## 4C 集合导航接入与退出

displayRootViewFor 接收 RootViewOptions 和末尾可空 context，run 接口不变；buildShell 提供接收框架窗口服务的重载。AppBootstrapper 配置 Shell/Home/Detail 映射，应用装配层提供共享服务及两个页面工厂。构造只选择 Home，激活由集合型 Conductor 传播。

从 Home 或 Detail 退出都只关闭根 Shell，集合型一次清空所有页面和选择，关闭并延迟回收成员。onExit 时根仍存活，子页可能已处理 DeferredDelete；测试分别验证当前子 View 先于子 VM、根 View 先于根 VM 释放，不要求旧页面活到根析构。

本轮实际示例启动测试从 Home 进入 Detail 后关闭窗口，自动及实际窗口退出均通过，见 [4C 验收记录](验收/4C验收记录.md)。Bootstrapper 不直接管理导航或 View 缓存，历史 [4B 验收记录](验收/4B验收记录.md) 保留原样。

## 验证

窗口服务、自动宿主和默认视图映射的当前验证见 [弹窗基础设施验收记录](验收/弹窗基础设施验收记录.md)。

showWindow 职责迁移及新增所有权/失败清理回归见 [根窗口职责迁移验收记录](验收/根窗口职责迁移验收记录.md)；早期验证过程见 [可行性评估](评估/根窗口职责迁移可行性评估.md)。本次保留当前激活时序，CM 的创建/绑定/激活顺序及普通 Item 窗口包装留待独立变更。

CaliburnBootstrapperTests 验证具体类型注入、Home 装载、根生命周期、View 先于 VM 释放、重复运行保护、失败清理和异常退出，并覆盖 configure 中查询后继续登记、进入 onStartup 前已经冻结以及 configure 失败不自动冻结。各场景由 CTest 在独立进程运行：注册表的映射和冻结状态均为进程级，不同场景需要为同一类型使用不同映射或保留空表；显式冻结不消除这项隔离需求。实际 AppBootstrapper 另有窗口关闭退出的集成场景。

回归用例还覆盖工厂和激活钩子内的展示重入、未运行实例对退出信号的隔离、服务解析期间拒绝登记，以及正常退出、配置失败、启动异常和释放异常时两种 Qt 退出策略的恢复。私有成员布局已调整，下游应用应重新编译，现有公开及受保护方法的签名保持不变。

以下保留 2026-10-06 原始 Bootstrapper 验收结果；4B 历史结果见 [4B 验收记录](验收/4B验收记录.md)，当前结果见 [4C 验收记录](验收/4C验收记录.md)。原始环境为 macOS arm64 / Qt 6.8.3：

| 检查 | 结果 |
| --- | --- |
| macos-local 全量构建 | 通过。 |
| CTest | 原有 core、composition、qml 与 16 个 Bootstrapper 场景全部通过，共 19 个测试项。 |
| all_qmllint | 框架与示例均通过。 |
| 仅框架构建及 qmllint | 关闭示例和测试后通过，不加入 Boost DI 或应用装配目标。 |

新增测试使用 offscreen/software 与 Basic 样式；当时未进行人工窗口操作或麒麟验证；4B 已另行完成本机实际窗口回归，麒麟仍待验证。构建与测试在沙箱外执行，避免沙箱内 Qt 工具无法识别 NEON 指令的问题。故意非法的既有 QML 夹具与静态插件重复链接继续产生预期诊断，不影响验收结果。

## Parent 协议与根生命周期

根 Shell 的逻辑 parentViewModel 为空；Bootstrapper 继续持有根 unique_ptr，不实现 IConductor，也不作为逻辑 Parent。退出先关闭根生命周期，再释放根 View/引擎，最后释放根 VM。已初始化单项 Conductor 关闭时仅处理当前项；普通停用后的旧对象不补发关闭生命周期，集合型清理全部成员；QObject 父树兜底回收未处理的延迟删除项。

Screen.tryClose 优先委托逻辑 Parent IConductor，否则直接关闭弱关联窗口；非 Conductor 的逻辑 Parent 也走窗口回退。桥接先拒绝原关闭事件，在调用栈退出后询问根 canClose，获准后再次调用窗口 close；其他 QML 处理仍可拒绝。根直接完成 deactivate(true) 时反向关窗，不重复守卫。普通停用不关窗；无有效关联时只诊断，不缓存请求。

5A/5B 的能力及历史验收继续保留。当前增量补齐根窗口双向桥接及 CM 风格 void 启动、退出钩子，见 [根窗口验收记录](验收/根窗口关闭守卫与生命周期验收记录.md)。旧 bool onStartup 重写需迁移为 void；onExit 从事件循环返回后前移到 aboutToQuit。配置和启动失败仍补调退出通知。直接 exit 或强制清理不询问守卫，多窗口和系统强制终止交互不在范围内。

独立模态窗口改造后，aboutToQuit 和最终 shutdown 都在根生命周期之前解除窗口服务关联，强制完成弹窗 Future，并保证弹窗 View/窗口先于引擎释放。onExit 时根 VM 和根 View 仍存活。见 [独立模态窗口验收](验收/独立模态窗口验收记录.md)。

第七批将配置冻结与根窗口定位统一迁入 [ViewLocator](ViewLocator.md)，示例通过模块资源根定位 Shell/Home/Detail。后续 QObject 接口化已放宽根工厂类型，本轮进一步采用先创建绑定、再激活显示及直接关闭弱关联窗口的顺序，所有权和退出钩子寿命保持不变。

## context 参数迁移

根窗口使用 `displayRootViewFor<T>(options = {}, context = std::nullopt)`。不传参数继续使用默认视图和展示设置；旧的 `displayRootViewFor<T>(options)` 调用保持原样；指定视图时可写 `displayRootViewFor<T>(options, QStringLiteral("Desktop"))`，只指定 context 时传 `({}, QStringLiteral("Desktop"))`。context 沿私有 displayRootView 传给 showWindow，RootViewOptions 及其 window 成员不保存 context；根窗口角色仍强制为 Primary。旧业务调用无需修改，消费工程仍需重新编译。


## 全局 IoC 入口

应用包含具体 Provider 与 `CaliburnMicroQt/IoC.h`，在自己的命名空间声明 `using IoC = TypedIoC<ApplicationInstanceProvider>`，即可使用 `IoC::Get<T>()` 获取 shared_ptr、`IoC::Create<T>()` 创建默认 unique_ptr。别名类型必须与安装的 Provider 一致，门面静态转换后直接转发模板调用，不校验请求或返回值，不包装构造异常。不提供名称或集合接口，也不向 QML 暴露容器。

请求必须在应用线程执行；未绑定、已解绑或弱 Provider 失效使用 CreationFailed 报告，原 Provider 错误继续传播。解绑后即使应用另持 Provider 也不能通过全局入口继续解析。没有公开绑定 setter；绑定凭据只在框架内部管理，异常清理和析构兜底不会清除其他上下文。未配置 Provider 的旧应用不自动发布全局容器。

没有新增 onWindowsReleased 或其他退出节点，不要求应用改变辅助 VM 的原有释放方式。当前验证见 [A1框架IoC验收记录](验收/A1框架IoC验收记录.md)。
