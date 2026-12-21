set_source_files_properties(qml/ViewHost.qml PROPERTIES QT_RESOURCE_ALIAS ViewHost.qml)
find_package(Qt6 6.8.3 REQUIRED COMPONENTS QuickControls2)
set_source_files_properties(qml/ConfirmActionView.qml PROPERTIES QT_RESOURCE_ALIAS ConfirmActionView.qml)
qt_add_qml_module(CaliburnMicroQt
    STATIC
    URI Caliburn.Micro.Qt
    VERSION 1.0
    CLASS_NAME CaliburnMicroQtPlugin
    RESOURCE_PREFIX /qt/qml
    SOURCES
        include/CaliburnMicroQt/IoC.h
        src/IoC.cpp
        src/IoCBinding.h
        include/CaliburnMicroQt/InstanceProvider.h
        include/CaliburnMicroQt/IInstanceProvider.h
        include/CaliburnMicroQt/InstanceError.h
        src/InstanceError.cpp
        include/CaliburnMicroQt/ProviderTraits.h
        src/FrameworkLog.h
        src/FrameworkLog.cpp
        include/CaliburnMicroQt/BootstrapperBase.h
        src/BootstrapperBase.cpp
        src/WindowViewBinding.h
        src/WindowViewBinding.cpp
        src/WindowConductor.h
        src/WindowConductor.cpp
        include/CaliburnMicroQt/ViewModelBase.h
        src/ViewModelBase.cpp
        include/CaliburnMicroQt/IChild.h
        include/CaliburnMicroQt/IActivate.h
        include/CaliburnMicroQt/DialogResult.h
        include/CaliburnMicroQt/DialogOptions.h
        src/DialogWindow.h
        src/DialogWindow.cpp
        src/DialogSession.h
        src/DialogSession.cpp
        include/CaliburnMicroQt/IDeactivate.h
        include/CaliburnMicroQt/ScreenExtensions.h
        include/CaliburnMicroQt/IParent.h
        include/CaliburnMicroQt/IGuardClose.h
        include/CaliburnMicroQt/ICloseStrategy.h
        include/CaliburnMicroQt/DefaultCloseStrategy.h
        src/DefaultCloseStrategy.cpp
        include/CaliburnMicroQt/IConductor.h
        include/CaliburnMicroQt/ConductorBase.h
        src/ConductorBase.cpp
        include/CaliburnMicroQt/ConductorBaseWithActiveItem.h
        src/ConductorBaseWithActiveItem.cpp
        include/CaliburnMicroQt/ScreenViewModel.h
        src/ScreenViewModel.cpp
        include/CaliburnMicroQt/ConductorSingleItem.h
        include/CaliburnMicroQt/Conductor.h
        src/ConductorSingleItem.cpp
        include/CaliburnMicroQt/ConductorCollectionOneActiveBase.h
        include/CaliburnMicroQt/ConductorCollectionOneActive.h
        src/ConductorCollectionOneActiveBase.cpp
        include/CaliburnMicroQt/ViewLocator.h
        src/ViewLocator.cpp
        src/ViewContext.h
        src/ViewRegistry.h
        src/ViewRegistry.cpp
        src/ViewHostState.h
        src/ViewHostState.cpp
        src/ViewModelLifetime.h
        src/ViewModelLifetime.cpp
        include/CaliburnMicroQt/WindowOptions.h
        include/CaliburnMicroQt/IWindowManagerLifecycle.h
        include/CaliburnMicroQt/IWindowManager.h
        include/CaliburnMicroQt/WindowManager.h
        include/CaliburnMicroQt/ConfirmationRequest.h
        include/CaliburnMicroQt/ConfirmActionViewModel.h
        src/ManagedWindow.h
        src/ManagedWindow.cpp
        src/WindowManager.cpp
        src/ConfirmActionViewModel.cpp
    QML_FILES qml/ViewHost.qml qml/ConfirmActionView.qml
)
add_library(Caliburn::MicroQt ALIAS CaliburnMicroQt)
target_include_directories(CaliburnMicroQt
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include/CaliburnMicroQt"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(CaliburnMicroQt PUBLIC Qt6::Core Qt6::Gui Qt6::Qml PRIVATE Qt6::Quick Qt6::QuickControls2)
