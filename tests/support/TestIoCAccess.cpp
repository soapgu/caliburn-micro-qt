#include "TestInstanceProvider.h"
#include <CaliburnMicroQt/IoC.h>

// 从不同编译单元访问同一模板实例，验证绑定不会按源文件隔离。
std::shared_ptr<int> resolveMarkerFromOtherUnit()
{
    return TypedIoC<TestInstanceProvider>::Get<int>();
}

std::shared_ptr<int> resolveFactoryMarkerFromOtherUnit()
{
    return TestAppIoC::Get<int>();
}
