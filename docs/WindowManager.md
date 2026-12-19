# WindowManager、普通窗口与独立模态窗口

窗口服务使用独立 QQuickWindow 承载 Item View，设置 Qt::Dialog、所属窗口 transientParent 和 Qt::ApplicationModal。保留 QFuture 异步返回，不引入 Widgets 或嵌套事件循环。验收状态见 [独立模态窗口验收记录](验收/独立模态窗口验收记录.md)；历史记录保持原样。

## C++ 接口与结果

```cpp
using DialogResult = std::optional<bool>;
template<class T>
bool showWindow(std::unique_ptr<T> model,
                const WindowOptions &options = {},
                const std::optional<QString> &context = std::nullopt);
QQuickWindow *windowFor(QObject *viewModel) const;
// 主窗正常关闭时额外发送专用信号。
void primaryWindowClosed();
void windowClosed(QObject *viewModel);
QFuture<DialogResult> showDialogAsync(std::unique_ptr<QObject> viewModel,
                                    QObject *requester,
                                    const DialogOptions &options = {},
                                    const std::optional<QString> &context = std::nullopt);
```

IWindowManager 是抽象 QObject 服务，WindowManager 提供具体实现，均不可由 QML 创建。模型允许普通 QObject，不要求继承 Screen 或确认 VM。currentDialog 返回 QObject*。DialogResult 定义于独立公开头文件 DialogResult.h。busy 表示服务持有弹窗或正在清理，currentDialog 返回尚未进入最终清理的 VM，守卫等待和拒绝期间保持不变。

true 表示接受，false 表示明确取消；空值表示 Escape、标题栏关闭、无结果 tryClose 或强制取消。无效参数通过 Future 交付 std::invalid_argument；忙、所属窗口不可用、映射或展示失败交付 std::runtime_error。激活与关闭生命周期异常通过 Future 交付。调用方应使用带 QObject 上下文的 then/onFailed，不在 GUI 线程阻塞等待；QFuture.cancel 不作为关闭窗口的协议。

## 窗口服务的内部结构

应用通常共享一个 `WindowManager`。服务登记一个主窗、多个辅助窗和至多一个弹窗会话，协调主窗关闭与两阶段退出。以下类型都在框架的 `src` 目录中，应用继续通过 `IWindowManager` 调用窗口服务。

| 私有类型 | 生命周期与职责 |
|---|---|
| `ManagedWindow` | 各自独占一个普通窗口的模型、QML 引擎和关闭桥接。 |
| `DialogSession` | 每次弹窗请求对应一个会话。负责校验、模型接管、关闭和异常处理、焦点恢复及 Future 交付。 |
| `DialogWindow` | 承载弹窗业务 View，处理外观、内容布局、屏幕范围内的居中定位和 Escape。 |
| `WindowConductor`、`WindowViewBinding` | 普通窗口和弹窗共用的关闭桥接及 Screen 弱关联。 |

### 普通窗口创建与释放

`ManagedWindow::create()` 加载并配置隐藏的 QML 窗口。主窗创建成功后，服务先关联主窗和引擎，再调用 `activateAndShow()` 建立关闭桥接、创建原生资源、激活模型并显示窗口。因此根模型可以在激活钩子里打开弹窗。任一步骤失败时，服务撤销该窗口的登记并释放已创建的资源。

普通窗口实际关闭时先处理模型关闭。主窗关闭还会取消在途弹窗并发送 `primaryWindowClosed()`。两类窗口都会发送 `windowClosed(QObject *)`。强制释放时，服务先移除登记，随后由 `ManagedWindow` 析构解除桥接、销毁引擎和 View，最后对尚未尝试关闭的模型执行收尾。

### 弹窗会话状态

正常流程为 `Starting → Active → Closing → Finishing → Finished`。启动期间取消或加载失败时跳过 `Active`，等启动调用栈退出后处理关闭。守卫等待或拒绝期间保持 `Active`，原请求仍可继续。

会话在 `Finishing` 阶段断开连接、销毁 View、关闭模型并安排延迟删除。此时 `busy` 仍为真，`currentDialog` 已为空。清理完成后服务将会话移入局部变量，先发出 `currentDialogChanged` 和 `busyChanged`，再由旧会话完成 Promise。Future 的同步续接可以直接发起下一次请求。

## 可选能力与主动关闭

普通窗口和弹窗均按需查询 IActivate、IDeactivate 和 IGuardClose。缺少激活或停用接口时跳过生命周期，缺少守卫时默认允许关闭。两类窗口只接收无 QObject 父对象且无逻辑 Parent 的模型。

窗口通过 IDeactivate 的带 QObject 上下文订阅方法接收尝试停用和完成通知。deactivated(true) 反向关闭窗口，deactivated(false) 不关窗；尝试关闭后不自动重试生命周期，即使钩子抛异常。

Screen.tryClose(result) 优先委托逻辑 Parent Conductor，否则通过内部窗口弱关联直接调用 close()；closeRequested 已移除。普通窗口忽略结果，内部弹窗通过 dialogResult 属性暂存 bool 或空值，由首次关闭事件固定本次结果。普通 QObject 仍可通过标题栏、Escape 关闭并返回空结果；实现 IDeactivate 后还可通过关闭完成通知反向关窗，该路径跳过守卫并返回空结果。不新增公开关闭请求接口。

## 普通窗口职责与所有权

`showWindow(std::unique_ptr<T>)` 按值接管模型，失败也会消费候选。模板在擦除类型前构造带有具体 `T*` 的 QVariant，供 QML 的 required 属性注入。请传入实际模型类型的独占指针。禁止把栈对象、Conductor 成员或其他所有者持有的裸指针重新包装为 unique_ptr。

模型必须没有 QObject 父对象和逻辑 Parent，调用方和模型须与服务同线程。跨线程候选通过 `deleteLater()` 交由所属线程回收，需要该线程处理延迟删除。模型移交后不得主动删除或重新设置 QObject 父对象。需要持续访问时，在移交前保存 `QPointer<T>`。

```cpp
auto model = std::make_unique<DisplayViewModel>(fourScreen);
QPointer<DisplayViewModel> display = model.get();
WindowOptions options;
options.role = WindowRole::Auxiliary;
if (!windows->showWindow(std::move(model), options))
    return;
QPointer<QQuickWindow> view = windows->windowFor(display);
```

单服务支持一个主窗和多个辅助窗。WindowOptions.role 默认为 WindowRole::Primary，重复主窗、弹窗请求未结束或 VM 已关联窗口时拒绝。WindowRole::Auxiliary 要求已有可用主窗；辅助窗独立创建引擎、桥接和原生窗口，不作为弹窗所属窗口。仅接纳本地或 qrc 映射，普通 View 必须直接为 QQuickWindow，不包装 Item。服务创建 QQmlApplicationEngine、注入 typed 模型和初始 visible=false、加载并校验 View、登记所属窗口并建立关闭桥接，然后调用 create() 创建隐藏的原生窗口资源，再激活模型，最后显式 show。普通窗口不占用 busy/currentDialog；根激活钩子中可以使用已关联的所属窗口打开弹窗。

参数、映射和加载失败诊断后返回 false；加载失败不激活模型，立即释放部分创建资源，服务可再次显示。激活异常先解除桥接并销毁 View，再对已经进入展示生命周期的模型执行一次关闭收尾，原异常继续传播。实际普通窗口关闭后的停用由服务执行，已尝试关闭的生命周期不重复；关闭异常在 Qt 回调中捕获并发出 windowCleanupFailed，Bootstrapper 据此保留失败退出码。

主窗成功关闭后，服务取消在途弹窗并保留普通窗口资源。仍打开的辅助窗不会被要求关闭，其守卫也不会被询问。辅助窗独立关闭时，服务仅排队释放该窗口的 View、引擎和模型，不影响主窗或其他辅助窗，也不自动重建。

普通窗口正常关闭时发出 `windowClosed(viewModel)`，主窗还会发出 `primaryWindowClosed()`。信号中的裸指针仅供同步观察，避免在排队回调中访问已销毁的模型。退出释放和意外销毁不发送正常关闭信号。窗口意外销毁时，服务排队清理对应的资源。旧窗口的待处理清理会随其管理对象一起销毁。

WindowManager 同时实现独立的 `IWindowManagerLifecycle` 接口，提供两阶段清理：

```cpp
void prepareForShutdown(); // 停用桥接、取消弹窗、兜底停用主模型，保留普通窗口资源。
void releaseWindows();     // 释放辅助窗，再释放主窗。每个窗口的 View 先于模型销毁。
```

Bootstrapper 在主线程响应 `aboutToQuit`，调用 `prepareForShutdown()` 后执行 `onExit()`。主模型的关闭只尝试一次，未独立关闭的辅助模型仍保留到最终清理。事件循环返回后，Bootstrapper 调用 `releaseWindows()`。每个 ManagedWindow 先解除桥接、销毁引擎和 View，再对已进入激活阶段且尚未尝试关闭的模型执行收尾，最后销毁模型。

**独立使用时必须显式释放。** VM 可以通过业务依赖持有 `shared_ptr<IWindowManager>`，窗口服务也通过 ManagedWindow 持有 VM。单纯丢弃外部共享指针可能让双方都无法析构。将作用域守卫放在覆盖整个窗口使用期的作用域内，确保正常返回与异常路径都能打破这个环。

```cpp
auto windows = std::make_shared<WindowManager>();
const auto cleanup = qScopeGuard([&] { windows->releaseWindows(); });
if (!windows->showWindow(std::make_unique<ShellViewModel>(windows)))
    return 1;
return app.exec();
```

使用 Bootstrapper 时框架已负责释放。强制释放不会再次询问交互守卫。

可从同一个服务对象查询生命周期能力：

```cpp
#include <CaliburnMicroQt/IWindowManagerLifecycle.h>

auto *lifecycle = qobject_cast<IWindowManagerLifecycle *>(service); // service 为 IWindowManager*
```

自定义服务若希望提供该能力，应自身实现接口并声明 Q_INTERFACES；不另行提供生命周期适配器。Bootstrapper 已支持可选提供器接入：从实际服务对象查询该接口，并通过接口进行清理与失败订阅；未配置提供器时继续默认窗口服务路径。

接口还提供 `subscribeWindowCleanupFailed(QObject *context, std::function<void()> callback)`，返回可用 QObject::disconnect 主动断开的连接。订阅直接连接既有 windowCleanupFailed 信号，context 或服务销毁时自动失效；空 context、空 callback 或 context 与服务线程不同则返回无效连接。所有接口方法在服务线程调用，回调为同线程通知，不得抛异常、销毁服务或重入清理。

重复准备和释放不会重复执行已尝试的关闭生命周期，不引入永久关闭标志。弹窗窗口和 View 同步释放，弹窗 VM 沿用 deleteLater 延迟回收，Future 完成不代表 VM 已实际析构。接口验证见 [窗口生命周期契约验收记录](验收/窗口生命周期契约验收记录.md)。

根 VM/引擎/桥接拆分与历史验证见 [职责迁移验收](验收/根窗口职责迁移验收记录.md)。当前已对齐 CM 3.2.0 的创建、绑定、激活、显示顺序及直接窗口关闭路径，见 [窗口直接关闭迁移](tryClose窗口直接关闭.md)；普通 Item 的通用窗口包装仍未支持。

## 窗口配置与诊断

WindowOptions 定义在公开头文件 WindowOptions.h：role 默认为 Primary；screen 是 QPointer<QScreen> 弱引用；geometry、flags、visibility 为可选覆盖；activateOnShow 默认 false。未指定的配置沿用 QML/Qt 行为。几何使用虚拟桌面逻辑坐标，setScreen 本身不会自动移动窗口。

服务在创建原生资源前应用屏幕、flags 和几何，在激活后应用显示状态并按需请求激活。主窗和辅助窗采用相同的创建与展示流程。未显式配置时，顶层窗口默认无父窗口和临时父窗口，模态属性为 `Qt::NonModal`。框架不会根据窗口角色覆盖 `parent`、`transientParent` 或 `modality`。窗口角色仅决定服务内的管理关系和关闭行为。框架不内置四屏尺寸、X11 flags 或 DPI 策略，这些由应用决定。

windowFor 在服务线程返回借用的 QQuickWindow*；VM 未关联或调用线程错误时返回 nullptr。调用方使用 QPointer 观察失效，仅在启动诊断/测试层读取几何、连接渲染信号，业务 VM 继续使用 tryClose。公开配置类型依赖 QtGui，框架 CMake 目标公开传递 Qt6::Gui。

弹窗使用独立公开类型 `DialogOptions`（`<CaliburnMicroQt/DialogOptions.h>`），包含 `QString title`（默认空字符串）和 `QColor backgroundColor`（默认无效颜色）。`showDialogAsync` 的第三个参数为展示选项、第四个参数为独立 context，两者均可省略；原有 (model, requester, options) 调用及 `DialogOptions{title}` 写法不变，消费工程需重新编译。标题在业务组件完成创建前设置，不从 VM 的 title 属性推断，也不改变正文标题。标题只在展示时复制一次，不提供动态绑定。弹窗尺寸、flags、屏幕及模态继续由框架管理，不复用 WindowOptions。

最小示例 HomeViewModel::reset 显式传入原生标题：

```cpp
DialogOptions options;
options.title = QStringLiteral("重置计数");
auto future = windows->showDialogAsync(std::move(dialog), this, options);
```

`backgroundColor` 未指定或为无效颜色时，弹窗客户区使用系统 `QPalette::Window`，并随系统调色板变化更新；指定有效颜色时，在业务视图加载前应用，并在本次弹窗存续期间保持该颜色。该选项不修改业务 View 的背景，调用方可传入与业务主题一致的颜色，统一现有 20 像素留白与内容区域的外观。原生标题栏由系统绘制，不受此选项控制。

```cpp
DialogOptions options{QStringLiteral("人员管理")};
options.backgroundColor = QColor(QStringLiteral("#FFFFFF"));
auto future = windows->showDialogAsync(std::move(dialog), this, options);
```

Bootstrapper 只订阅 `primaryWindowClosed()` 触发应用退出，辅助窗关闭不会触发退出。框架不为普通窗口自动绑定 Esc，既有模态弹窗 Escape 行为保持不变。

## 内部窗口关联

`showWindow`、`showDialogAsync` 是公开展示入口。showWindow 在主窗加载后自动关联弹窗所属窗口及其 QML 引擎，以主窗 contentItem 作为后备焦点，不向业务内容树或 Overlay 插入宿主。

`attachToWindow`、`detachFromWindow` 为 private，只供 WindowManager 内部建立和解除关联；不支持外部窗口手动接入，也不支持在普通窗口继续显示时由调用方单独解除弹窗关联。窗口资源及其关联状态由同一服务维护。

不经过 Bootstrapper 时，同样先调用 showWindow 显示普通窗口，再通过 showDialogAsync 展示弹窗。替换主窗须先 releaseWindows，再调用 showWindow；新增辅助窗使用 Auxiliary 角色，辅助窗候选加载或激活失败只清理该候选。prepareForShutdown 是应用退出准备入口，执行后不能继续使用该窗口展示弹窗；恢复展示须释放旧窗口并重新创建。

退出准备、所属窗口或引擎销毁会强制清理弹窗并结束 Future，不询问交互守卫。普通窗口的模型和引擎由 ManagedWindow 独占。

## 展示与关闭守卫

每次请求由 C++ 创建私有 DialogWindow（QQuickWindow）与新的业务 View，不再加载 DialogWindow.qml；沿用所属窗口的 QML 引擎、ViewLocator 和 ViewHost，业务 View 仍须以 Item 为根并声明匹配的 typed viewModel。缺失资源、非 Item、语法错误或注入不匹配均结束请求并交付异常。初始窗口尺寸取业务 View 隐式尺寸（未提供时回退为 360 × 220）加四周各 20 像素内容边距，并限制在所属屏幕可用区域内；内容随窗口缩放。窗口背景跟随应用窗口调色板。

弹窗 VM 在初始化或激活钩子中调用 `tryClose(result)` 会被忽略，不询问守卫、不保留结果，也不会在显示后补执行。请求者销毁、服务退出和激活异常仍触发清理。

弹窗显示后，VM 的 tryClose(result)、Escape 和标题栏关闭都经私有 WindowConductor 调用 canClose。原关闭事件立即拒绝，排队检查许可；许可通过后恢复关闭，跳过本桥接的重复询问，原有 QML onClosing 仍可拒绝。

等待及提交期间重复关闭不重新检查、不覆盖首次结果。守卫拒绝、抛异常或 QML 拒绝时保留窗口和 VM、丢弃本次结果，Future 保持未完成；以后可重新请求关闭。守卫异常在 Qt 边界记录。守卫按主线程回调一次的现有契约执行，不增加通用请求队列或代次协调。

直接完成 deactivate(true) 会反向请求关闭窗口并跳过守卫；普通停用不关闭窗口。已尝试的关闭生命周期不自动重试，已完成的关闭不再执行一次。其他关闭处理仍可拒绝窗口关闭；直接提交的 VM 状态不会回滚。

## 所有权与清理顺序

showDialogAsync 按值消费 unique_ptr，拒绝时同样回收候选。只接纳无 QObject 父对象且与服务同线程的 QObject；实现 IChild 时要求无逻辑 Parent，实现 IActivate 时要求未激活；请求者须非空且同线程。错误线程候选通过 deleteLater 在所属线程回收，调用方负责其事件循环和寿命。

接纳后由 WindowManager 的 QObject 父树持有 VM，设置 CppOwnership，逻辑 Parent 保持为空。先装配内部窗口与业务 View，设置所属关系、尺寸和关闭桥接，再调用可选 IActivate。激活结束后才创建原生窗口资源并显示。Screen 首次初始化由 activate 完成。窗口同样由服务持有，transientParent 仅表达所属关系。确认 VM 通过 QPointer 借用服务，避免 shared_ptr 环。

实际关闭成功后先断开桥接并释放窗口父树，同步卸载、销毁 View/Loader；再执行一次 VM 关闭生命周期、安排 VM deleteLater，最后完成 Future。整个清理过程保持 busy。请求者销毁、解除关联、窗口/引擎失效及服务析构直接清理，不等待许可。VM 意外销毁时先完成其销毁通知，再结束窗口与 Future，不调用失效对象生命周期。外部直接销毁窗口时，等待窗口及子 View 析构完成后再执行 VM 生命周期。迟到许可通过桥接 QPointer 检查，不访问已销毁对象。

## 输入、焦点与业务接入

独立窗口以 ApplicationModal 限制应用其他窗口的用户输入；事件循环和程序调用继续执行。外部点击不关闭；Tab/Shift+Tab 在弹窗窗口内遍历，确认框默认聚焦取消。Escape 提交空结果，Return、Enter 和 Space 保持焦点控件的正常行为。

打开前保存所属窗口焦点，显示后激活弹窗并聚焦业务 View。正常关闭后排队激活所属窗口、恢复有效且可见启用的原焦点，否则使用后备焦点。已有新弹窗、强制清理、所属窗口不可见或销毁时跳过恢复。

ConfirmationRequest 保存文案，ConfirmActionViewModel 仅接收 ConfirmationRequest，通过 tryClose(true/false) 提交接受或取消，不依赖窗口服务。确认视图经 ViewLocator 的统一规则在框架搜索根内定位；应用可在匹配的搜索根下部署 `views/ConfirmActionView.qml`，也可在冻结前显式登记覆盖。选定覆盖后加载或注入失败不回退。Home 重置和 Detail 离开确认保留 Future 业务续接，只有 true 授权业务操作。页面以 QPointer 借用自己的确认框，停用时调用 tryClose(std::nullopt) 请求关闭；关闭检查排队执行，守卫或 QML 可拒绝。请求者销毁时由窗口服务自动强制清理，不提供公开的按请求者取消接口。

## 迁移与 CM 对齐边界

普通窗口旧版 `showWindow(QVariant)` 借用接口已删除。调用方改用 `showWindow(std::move(model), options, context)`，需要重新展示时创建新模型。自定义服务及测试替身改为覆盖以下受保护的虚方法，并重新编译。

```cpp
bool showWindowCore(std::unique_ptr<QObject> model, const QVariant &typedModel,
                    const WindowOptions &options,
                    const std::optional<QString> &context) override;
```

使用 `model` 管理寿命，使用 `typedModel` 注入同一对象。自定义服务须在主窗正常关闭时发送 `primaryWindowClosed()`，保留通用关闭通知。接入 Bootstrapper 时，还须实现退出准备、资源释放与失败通知，保证根模型在退出钩子前完成停用。弹窗 API 保持不变，业务可调用 `vm->tryClose(result)` 提交结果。

旧 DialogHost、DialogHostState 及其 manager/available/requestId/failed/dismiss/released 手动宿主协议已移除。应用应删除旧 QML 宿主声明，由 Bootstrapper 委托 showWindow 创建窗口，或在独立用法中直接调用 showWindow。原公开 attachToWindow / detachFromWindow 已收为 private，外部窗口手动接入不再支持。内部 DialogWindow 为私有 C++ 类型，不注册为公开 QML 类型；旧 DialogWindow.qml 资源已移除，测试和业务不得依赖其内部属性作为 SDK。

与 CM 3.2.0 对齐：独立窗口包装普通 View；窗口与 VM 统一守卫及双向关闭桥接。保留的适配差异是 QFuture 异步结果、Qt 对象所有权与延迟回收。单服务只允许一个弹窗；弹窗守卫中再次打开弹窗仍按忙状态失败，不支持嵌套模态窗口。系统强制退出与资源清理不等待交互许可。

根窗口定位、弹窗预检查和内部 ViewHost 均经 [ViewLocator](ViewLocator.md) 查询。窗口服务与根工厂均允许 QObject 模型。选定资源的加载、根类型或注入错误不会触发其他候选尝试。公开签名与迁移说明见 [接口化迁移](接口化迁移.md)。

## context 视图选择

context 是独立的 `const std::optional<QString>&` 参数，默认 `std::nullopt`：showWindow 的第三个参数、showDialogAsync 的第四个参数，均位于 options 之后。根窗口通过 `displayRootViewFor<T>(options, context)` 传递。WindowOptions 和 DialogOptions 仅保留展示配置，不保存 context。普通窗口将该参数传给 ViewLocator，弹窗预检与实际 ViewHost 装配使用同一个 context；指定 context 未匹配时窗口返回 false，弹窗 Future 以异常完成，不回退默认 View。参数职责与定位行为参考 CM 3.2.0；Qt 保留弹窗必填 requester 第二位，并将 context 追加到末尾以兼容旧业务调用，参数顺序不照搬 CM。普通窗口调用方须迁移模型所有权并重新编译。

context 只控制 View 选择，不放宽同一 VM 只能关联一个受管窗口的约束，不增加实例缓存或改变关闭守卫和所有权。完整用法见 [Multi-View](Multi-View.md)。
