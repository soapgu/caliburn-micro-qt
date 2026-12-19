#include "AppBootstrapper.h"
#include "ViewModelComposition.h"
#include <CaliburnMicroQt/ViewLocator.h>
#include <QQuickStyle>

bool AppBootstrapper::configure()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    return registerRootFactory<ShellViewModel>([this] {
            return buildShell(windowManager());
        })
        && ViewLocator::addSearchRoot({QUrl(QStringLiteral("qrc:/qt/qml/CaliburnExample/"))});
}

void AppBootstrapper::onStartup()
{
    if (!displayRootViewFor<ShellViewModel>())
        return;
}
