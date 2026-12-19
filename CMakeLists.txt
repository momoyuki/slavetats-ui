cmake_minimum_required(VERSION 3.21)
message("Using toolchain file ${CMAKE_TOOLCHAIN_FILE}.")

project(SlaveTatsUI VERSION 1.9.2 DESCRIPTION "Native SlaveTats UI plugin" LANGUAGES CXX)
find_package(Git QUIET)
set(SLAVETATSUI_GIT_REVISION "unknown")
if(Git_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${PROJECT_SOURCE_DIR}" rev-parse --short=7 HEAD
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        OUTPUT_VARIABLE SLAVETATSUI_GIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE SLAVETATSUI_GIT_RESULT
        ERROR_QUIET
    )
    if(SLAVETATSUI_GIT_RESULT EQUAL 0)
        set(SLAVETATSUI_GIT_REVISION "${SLAVETATSUI_GIT_HASH}")
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -c "safe.directory=${PROJECT_SOURCE_DIR}" status --porcelain --untracked-files=no
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE SLAVETATSUI_GIT_CHANGES
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(SLAVETATSUI_GIT_CHANGES)
            string(APPEND SLAVETATSUI_GIT_REVISION "-dirty")
        endif()
    endif()
endif()
message(STATUS "SlaveTatsUI build revision: ${SLAVETATSUI_GIT_REVISION}")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(GNUInstallDirs)
include(CTest)
include(FetchContent)

set(KEYBIND_INSPECTOR_BUILD_PLUGIN OFF CACHE BOOL "" FORCE)
set(KEYBIND_INSPECTOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    keybind_inspector
    GIT_REPOSITORY https://github.com/momoyuki/keybind-inspector-skse.git
    GIT_TAG 103d48175ac18865bfcb9c464a72d8c410681287
)
FetchContent_MakeAvailable(keybind_inspector)

add_library(SlaveTatsUILocalization STATIC src/localization/TranslationCatalog.cpp)
target_include_directories(SlaveTatsUILocalization PUBLIC src)
if(MSVC)
    target_compile_options(SlaveTatsUILocalization PRIVATE /utf-8)
endif()
if(BUILD_TESTING)
    add_executable(TranslationCatalogTests tests/localization/TranslationCatalogTests.cpp)
    target_link_libraries(TranslationCatalogTests PRIVATE SlaveTatsUILocalization)
    if(MSVC)
        target_compile_options(TranslationCatalogTests PRIVATE /utf-8)
    endif()
    add_test(NAME TranslationCatalogTests COMMAND TranslationCatalogTests
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/translations")
endif()

if(BUILD_TESTING)
    add_executable(CatalogPreviewCommitTests tests/native/CatalogPreviewCommitTests.cpp src/native/CatalogPreviewModel.cpp)
    target_include_directories(CatalogPreviewCommitTests PRIVATE src)
    add_test(NAME CatalogPreviewCommitTests COMMAND CatalogPreviewCommitTests)
    add_executable(CatalogPreviewProbeTests tests/native/CatalogPreviewProbeTests.cpp)
    target_include_directories(CatalogPreviewProbeTests PRIVATE src)
    add_test(NAME CatalogPreviewProbeTests COMMAND CatalogPreviewProbeTests)
    add_executable(CatalogPreviewVisualSessionTests
        tests/runtime/CatalogPreviewVisualSessionTests.cpp
        src/runtime/CatalogPreviewVisualSession.cpp
        src/textures/TextureResolver.cpp)
    target_include_directories(CatalogPreviewVisualSessionTests PRIVATE src)
    add_test(NAME CatalogPreviewVisualSessionTests COMMAND CatalogPreviewVisualSessionTests)
    add_executable(SkeeNodePropertyAccessTests
        tests/runtime/SkeeNodePropertyAccessTests.cpp
        src/runtime/SkeeNodePropertyAccess.cpp)
    target_include_directories(SkeeNodePropertyAccessTests PRIVATE src)
    add_test(NAME SkeeNodePropertyAccessTests COMMAND SkeeNodePropertyAccessTests)
    add_executable(CatalogPreviewServiceTests
        tests/core/CatalogPreviewServiceTests.cpp
        src/core/SlaveTatsService.cpp)
    target_include_directories(CatalogPreviewServiceTests PRIVATE src)
    add_test(NAME CatalogPreviewServiceTests COMMAND CatalogPreviewServiceTests)
    add_executable(CatalogPreviewRuntimeSessionTests
        tests/runtime/CatalogPreviewRuntimeSessionTests.cpp
        src/runtime/CatalogPreviewRuntimeSession.cpp
        src/runtime/CatalogPreviewVisualSession.cpp
        src/textures/TextureResolver.cpp)
    target_include_directories(CatalogPreviewRuntimeSessionTests PRIVATE src)
    add_test(NAME CatalogPreviewRuntimeSessionTests COMMAND CatalogPreviewRuntimeSessionTests)
    add_executable(SkeeCapabilityProbeTests tests/runtime/SkeeCapabilityProbeTests.cpp)
    target_include_directories(SkeeCapabilityProbeTests PRIVATE src)
    add_test(NAME SkeeCapabilityProbeTests COMMAND SkeeCapabilityProbeTests)
    add_executable(CatalogPreviewModelTests tests/native/CatalogPreviewModelTests.cpp src/native/CatalogPreviewModel.cpp)
    target_include_directories(CatalogPreviewModelTests PRIVATE src)
    add_test(NAME CatalogPreviewModelTests COMMAND CatalogPreviewModelTests)
    add_executable(PrepareTattooApplyTests tests/runtime/PrepareTattooApplyTests.cpp)
    target_include_directories(PrepareTattooApplyTests PRIVATE src)
    add_test(NAME PrepareTattooApplyTests COMMAND PrepareTattooApplyTests)
endif()

set(headers
    include/SKSEMenuFramework.h
    include/KeybindInspectorAPI.h
    include/SmoothCamAPI.h
    include/FLICK/FUCK_API.h
    include/FLICK/imgui/imgui.h
    include/FLICK/imgui/imconfig.h
    include/SlaveTatsNG_Interface.h
    include/SlaveTatsNG_InterfaceV2.h
    src/runtime/SlaveTatsNgInterface.h
    src/runtime/SlaveTatsNgApiAdapter.h
    include/JContainers/jc_interface.h
    include/JContainers/jcontainers_constants.h
    include/jcontainers_mini.h
    src/pch.h
    src/native/MenuFrameworkPort.h
    src/native/NativeMenu.h
    src/native/BrowserCameraSession.h
    src/native/BrowserCameraPose.h
    src/native/BrowserCameraCoordinator.h
    src/native/SkyrimBrowserCameraPort.h
    src/native/CameraControlLease.h
    src/native/FlickLauncher.h
    src/native/OfficialFlickPort.h
    src/native/OfficialMenuFrameworkAdapter.h
    src/native/LauncherHotkeyPresentation.h
    src/native/NativeCatalogBrowserModel.h
    src/native/NativeSlotWorkflowModel.h
    src/native/NativeSlotWorkflowRuntime.h
    src/native/NativeThumbnailController.h
    src/native/NativeThumbnailRuntime.h
    src/native/NativeAssetAuditRuntime.h
    src/native/CacheBuildPerfLog.h
    src/native/D3D11NativeThumbnailSource.h
    src/integrations/SLOArousedProvider.h
    src/integrations/KeybindConflictBridge.h
    src/integrations/SkyrimKeybindRuntime.h
    src/reactive/ReactiveTattooProfile.h
    src/reactive/ReactiveTattooEvaluator.h
    src/reactive/ReactiveSlotStore.h
    src/reactive/ReactiveTattooCoordinator.h
    src/core/ITattooRuntime.h
    src/core/SlaveTatsService.h
    src/core/TattooModels.h
    src/core/TattooLoadoutModels.h
    src/core/TattooLoadoutPlanner.h
    src/runtime/OverlaySlotConfiguration.h
    src/runtime/AppliedTattooHandleMembership.h
    src/runtime/SlaveTatsAlpha.h
    src/runtime/ApplicationRuntime.h
    src/runtime/HotkeyBinding.h
    src/runtime/ThumbnailCacheSetting.h
    src/runtime/TattoosPerRowSetting.h
    src/runtime/MenuSideSetting.h
    src/runtime/PluginConfigFile.h
    src/runtime/FavoriteStore.h
    src/runtime/RecentTattooStore.h
    src/runtime/AppearancePresetStore.h
    src/runtime/TattooLoadoutStore.h
    src/runtime/TattooLoadoutOrchestration.h
    src/runtime/UpdateTattooAppearanceOrchestration.h
    src/runtime/SlaveTatsRuntime.h
    src/repository/AsciiFold.h
    src/repository/TattooCatalogLoader.h
    src/repository/TattooCatalogStore.h
    src/repository/TattooAssetAuditor.h
    src/repository/TattooRepository.h
    src/repository/FavoriteIdentity.h
    src/repository/RecentTattooIdentity.h
    src/repository/TattooSourceParser.h
    src/textures/D3D11TextureManager.h
    src/textures/D3D11TextureUploader.h
    src/textures/DdsDecoder.h
    src/repository/TattooSourceScanner.h
    src/textures/ExactStreamReader.h
    src/textures/TextureManager.h
    src/textures/TextureResolver.h
)

set(sources
    src/native/CatalogPreviewProbe.cpp
    src/native/CatalogPreviewModel.cpp
    src/main.cpp
    src/native/NativeMenu.cpp
    src/native/BrowserCameraSession.cpp
    src/native/BrowserCameraPreferenceStore.cpp
    src/native/BrowserCameraPose.cpp
    src/native/BrowserCameraCoordinator.cpp
    src/native/SkyrimBrowserCameraPort.cpp
    src/native/CameraControlLease.cpp
    src/native/FlickLauncher.cpp
    src/native/OfficialFlickPort.cpp
    src/native/OfficialMenuFrameworkAdapter.cpp
    src/native/LauncherHotkeyPresentation.cpp
    src/native/NativeCatalogBrowserModel.cpp
    src/native/NativeSlotWorkflowModel.cpp
    src/native/NearbyActorProvider.cpp
    src/native/LoadedActorProvider.cpp
    src/native/NativeSlotWorkflowRuntime.cpp
    src/native/NativeThumbnailController.cpp
    src/native/NativeThumbnailRuntime.cpp
    src/native/NativeAssetAuditRuntime.cpp
    src/native/D3D11NativeThumbnailSource.cpp
    src/integrations/SLOArousedProvider.cpp
    src/integrations/KeybindConflictBridge.cpp
    src/integrations/SkyrimKeybindRuntime.cpp
    src/reactive/ReactiveTattooEvaluator.cpp
    src/reactive/ReactiveSlotStore.cpp
    src/reactive/ReactiveTattooCoordinator.cpp
    src/core/SlaveTatsService.cpp
    src/core/TattooLoadoutPlanner.cpp
    src/runtime/OverlaySlotConfiguration.cpp
    src/runtime/ApplicationRuntime.cpp
    src/runtime/LanguageSetting.cpp
    src/runtime/HotkeyBinding.cpp
    src/runtime/ThumbnailBackgroundSetting.cpp
    src/runtime/ThumbnailCacheSetting.cpp
    src/runtime/LivePreviewSetting.cpp
    src/runtime/ThumbnailTierSetting.cpp
    src/runtime/TattoosPerRowSetting.cpp
    src/runtime/MenuSideSetting.cpp
    src/runtime/PluginConfigFile.cpp
    src/runtime/FavoriteStore.cpp
    src/runtime/RecentTattooStore.cpp
    src/runtime/AppearancePresetStore.cpp
    src/runtime/TattooLoadoutStore.cpp
    src/runtime/TattooLoadoutOrchestration.cpp
    src/runtime/UpdateTattooAppearanceOrchestration.cpp
    src/runtime/SlaveTatsNgApiAdapter.cpp
    src/runtime/SlaveTatsRuntime.cpp
    src/runtime/CatalogPreviewVisualSession.cpp
    src/runtime/CatalogPreviewRuntimeSession.cpp
    src/runtime/SkeeNodePropertyAccess.cpp
    src/runtime/SkyrimCatalogPreviewBindings.cpp
    src/repository/TattooCatalogLoader.cpp
    src/repository/TattooCatalogStore.cpp
    src/repository/TattooAssetAuditor.cpp
    src/textures/D3D11TextureManager.cpp
    src/textures/D3D11TextureUploader.cpp
    src/textures/ThumbnailDiskCache.cpp
    src/textures/DdsDecoder.cpp
    src/repository/TattooRepository.cpp
    src/repository/TattooSourceParser.cpp
    src/repository/TattooSourceScanner.cpp
    src/textures/TextureResolver.cpp
)

find_package(CommonLibSSE CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(directxtex CONFIG REQUIRED)

add_commonlibsse_plugin(${PROJECT_NAME} USE_ADDRESS_LIBRARY SOURCES ${headers} ${sources})
add_library("${PROJECT_NAME}::${PROJECT_NAME}" ALIAS "${PROJECT_NAME}")
target_compile_definitions(${PROJECT_NAME} PRIVATE
    SLAVETATSUI_VERSION="${PROJECT_VERSION}"
    SLAVETATSUI_GIT_REVISION="${SLAVETATSUI_GIT_REVISION}"
)

target_include_directories(${PROJECT_NAME}
    PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/FLICK/imgui>
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
    nlohmann_json::nlohmann_json
    SlaveTatsUILocalization
    KeybindInspector::Core
    d3d11
    Microsoft::DirectXTex
)

target_precompile_headers(${PROJECT_NAME} PRIVATE src/pch.h)

if(BUILD_TESTING)
    add_executable(BrowserCameraPreferenceStoreTests
        tests/native/BrowserCameraPreferenceStoreTests.cpp
        src/native/BrowserCameraPreferenceStore.cpp
        src/native/BrowserCameraPose.cpp
        src/runtime/PluginConfigFile.cpp)
    target_include_directories(BrowserCameraPreferenceStoreTests PRIVATE src)
    target_link_libraries(BrowserCameraPreferenceStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME BrowserCameraPreferenceStoreTests COMMAND BrowserCameraPreferenceStoreTests)
    add_executable(ThumbnailBackgroundSettingTests
        tests/runtime/ThumbnailBackgroundSettingTests.cpp
        src/runtime/ThumbnailBackgroundSetting.cpp
        src/runtime/PluginConfigFile.cpp)
    target_include_directories(ThumbnailBackgroundSettingTests PRIVATE src)
    target_link_libraries(ThumbnailBackgroundSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME ThumbnailBackgroundSettingTests COMMAND ThumbnailBackgroundSettingTests)
    add_executable(LivePreviewSettingTests
        tests/runtime/LivePreviewSettingTests.cpp
        src/runtime/LivePreviewSetting.cpp
        src/runtime/PluginConfigFile.cpp)
    target_include_directories(LivePreviewSettingTests PRIVATE src)
    target_link_libraries(LivePreviewSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME LivePreviewSettingTests COMMAND LivePreviewSettingTests)
    add_executable(BrowserCameraPoseTests
        src/native/BrowserCameraPose.cpp
        tests/native/BrowserCameraPoseTests.cpp
    )
    target_include_directories(BrowserCameraPoseTests PRIVATE src)
    add_test(NAME BrowserCameraPoseTests COMMAND BrowserCameraPoseTests)

    add_executable(CameraControlLeaseTests
        src/native/CameraControlLease.cpp
        tests/native/CameraControlLeaseTests.cpp
    )
    target_include_directories(CameraControlLeaseTests PRIVATE src)
    add_test(NAME CameraControlLeaseTests COMMAND CameraControlLeaseTests)

    add_executable(BrowserCameraCoordinatorTests
        src/native/BrowserCameraSession.cpp
        src/native/BrowserCameraCoordinator.cpp
        tests/native/BrowserCameraCoordinatorTests.cpp
    )
    target_include_directories(BrowserCameraCoordinatorTests PRIVATE src)
    add_test(NAME BrowserCameraCoordinatorTests COMMAND BrowserCameraCoordinatorTests)

    add_executable(BrowserCameraSessionTests
        src/native/BrowserCameraSession.cpp
        tests/native/BrowserCameraSessionTests.cpp
    )
    target_include_directories(BrowserCameraSessionTests PRIVATE src)
    add_test(NAME BrowserCameraSessionTests COMMAND BrowserCameraSessionTests)

    add_executable(ThumbnailCacheSettingTests
        src/runtime/ThumbnailCacheSetting.cpp
        src/runtime/PluginConfigFile.cpp
        tests/runtime/ThumbnailCacheSettingTests.cpp
    )
    target_include_directories(ThumbnailCacheSettingTests PRIVATE src)
    target_link_libraries(ThumbnailCacheSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME ThumbnailCacheSettingTests COMMAND ThumbnailCacheSettingTests)

    add_executable(TattoosPerRowSettingTests
        src/runtime/TattoosPerRowSetting.cpp
        src/runtime/PluginConfigFile.cpp
        tests/runtime/TattoosPerRowSettingTests.cpp
    )
    target_include_directories(TattoosPerRowSettingTests PRIVATE src)
    target_link_libraries(TattoosPerRowSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME TattoosPerRowSettingTests COMMAND TattoosPerRowSettingTests)

    add_executable(ThumbnailTierPolicyTests
        tests/runtime/ThumbnailTierPolicyTests.cpp
    )
    target_include_directories(ThumbnailTierPolicyTests PRIVATE src)
    add_test(NAME ThumbnailTierPolicyTests COMMAND ThumbnailTierPolicyTests)

    add_executable(ThumbnailTierSettingTests
        src/runtime/ThumbnailTierSetting.cpp
        src/runtime/PluginConfigFile.cpp
        tests/runtime/ThumbnailTierSettingTests.cpp
    )
    target_include_directories(ThumbnailTierSettingTests PRIVATE src)
    target_link_libraries(ThumbnailTierSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME ThumbnailTierSettingTests COMMAND ThumbnailTierSettingTests)

    add_executable(MenuSideSettingTests
        src/runtime/MenuSideSetting.cpp
        src/runtime/PluginConfigFile.cpp
        tests/runtime/MenuSideSettingTests.cpp
    )
    target_include_directories(MenuSideSettingTests PRIVATE src)
    target_link_libraries(MenuSideSettingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME MenuSideSettingTests COMMAND MenuSideSettingTests)

    add_executable(LanguageSettingTests
        tests/runtime/LanguageSettingTests.cpp
        src/runtime/LanguageSetting.cpp
        src/runtime/PluginConfigFile.cpp)
    target_include_directories(LanguageSettingTests PRIVATE src)
    target_link_libraries(LanguageSettingTests PRIVATE nlohmann_json::nlohmann_json SlaveTatsUILocalization)
    add_test(NAME LanguageSettingTests COMMAND LanguageSettingTests)

    add_executable(HotkeyBindingTests
        src/runtime/HotkeyBinding.cpp
        src/runtime/PluginConfigFile.cpp
        tests/runtime/HotkeyBindingTests.cpp
    )
    target_include_directories(HotkeyBindingTests PRIVATE src)
    target_link_libraries(HotkeyBindingTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME HotkeyBindingTests COMMAND HotkeyBindingTests)

    add_executable(PluginConfigFileTests
        src/runtime/PluginConfigFile.cpp
        tests/runtime/PluginConfigFileTests.cpp
    )
    target_include_directories(PluginConfigFileTests PRIVATE src)
    target_link_libraries(PluginConfigFileTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME PluginConfigFileTests COMMAND PluginConfigFileTests)

    add_executable(FavoriteStoreTests
        src/runtime/PluginConfigFile.cpp
        src/runtime/FavoriteStore.cpp
        tests/runtime/FavoriteStoreTests.cpp
    )
    target_include_directories(FavoriteStoreTests PRIVATE src)
    target_link_libraries(FavoriteStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME FavoriteStoreTests COMMAND FavoriteStoreTests)

    add_executable(RecentTattooStoreTests
        src/runtime/PluginConfigFile.cpp
        src/runtime/RecentTattooStore.cpp
        tests/runtime/RecentTattooStoreTests.cpp
    )
    target_include_directories(RecentTattooStoreTests PRIVATE src)
    target_link_libraries(RecentTattooStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME RecentTattooStoreTests COMMAND RecentTattooStoreTests)

    add_executable(AppearancePresetStoreTests
        src/runtime/PluginConfigFile.cpp
        src/runtime/AppearancePresetStore.cpp
        src/runtime/HotkeyBinding.cpp
        src/runtime/FavoriteStore.cpp
        src/runtime/RecentTattooStore.cpp
        tests/runtime/AppearancePresetStoreTests.cpp
    )
    target_include_directories(AppearancePresetStoreTests PRIVATE src)
    target_link_libraries(AppearancePresetStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME AppearancePresetStoreTests COMMAND AppearancePresetStoreTests)

    add_executable(TattooLoadoutStoreTests
        src/runtime/PluginConfigFile.cpp
        src/runtime/HotkeyBinding.cpp
        src/runtime/FavoriteStore.cpp
        src/runtime/RecentTattooStore.cpp
        src/runtime/AppearancePresetStore.cpp
        src/runtime/TattooLoadoutStore.cpp
        tests/runtime/TattooLoadoutStoreTests.cpp
    )
    target_include_directories(TattooLoadoutStoreTests PRIVATE src)
    target_link_libraries(TattooLoadoutStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME TattooLoadoutStoreTests COMMAND TattooLoadoutStoreTests)

    add_executable(NativeThumbnailWorkerTests tests/native/NativeThumbnailWorkerTests.cpp)
    target_include_directories(NativeThumbnailWorkerTests PRIVATE src)
    add_test(NAME NativeThumbnailWorkerTests COMMAND NativeThumbnailWorkerTests)
    set_tests_properties(NativeThumbnailWorkerTests PROPERTIES TIMEOUT 30)

    add_executable(NativeThumbnailRuntimeTests
        src/textures/TextureResolver.cpp
        src/native/NativeThumbnailController.cpp
        src/native/NativeThumbnailRuntime.cpp
        src/repository/TattooRepository.cpp
        tests/native/NativeThumbnailRuntimeTests.cpp
    )
    target_include_directories(NativeThumbnailRuntimeTests PRIVATE src)
    add_test(NAME NativeThumbnailRuntimeTests COMMAND NativeThumbnailRuntimeTests)

    add_executable(D3D11NativeThumbnailSourceTests
        src/native/D3D11NativeThumbnailSource.cpp
        src/textures/D3D11TextureManager.cpp
        src/textures/ThumbnailDiskCache.cpp
        src/textures/D3D11TextureUploader.cpp
        src/textures/DdsDecoder.cpp
        src/textures/TextureResolver.cpp
        tests/native/D3D11NativeThumbnailSourceTests.cpp
    )
    target_include_directories(D3D11NativeThumbnailSourceTests PRIVATE src)
    target_link_libraries(D3D11NativeThumbnailSourceTests PRIVATE Microsoft::DirectXTex d3d11)
    add_test(NAME D3D11NativeThumbnailSourceTests COMMAND D3D11NativeThumbnailSourceTests)

    add_executable(NativeThumbnailControllerTests
        src/textures/TextureResolver.cpp
        src/native/NativeThumbnailController.cpp
        src/repository/TattooRepository.cpp
        tests/native/NativeThumbnailControllerTests.cpp
    )
    target_include_directories(NativeThumbnailControllerTests PRIVATE src)
    add_test(NAME NativeThumbnailControllerTests COMMAND NativeThumbnailControllerTests)

    add_executable(NativeCatalogBrowserModelTests
        src/native/NativeCatalogBrowserModel.cpp
        src/repository/TattooRepository.cpp
        tests/native/NativeCatalogBrowserModelTests.cpp
    )
    target_include_directories(NativeCatalogBrowserModelTests PRIVATE src)
    add_test(NAME NativeCatalogBrowserModelTests COMMAND NativeCatalogBrowserModelTests)

    add_executable(NativeSlotWorkflowModelTests
        src/textures/TextureResolver.cpp
        src/native/NativeSlotWorkflowModel.cpp
        src/native/NativeCatalogBrowserModel.cpp
        src/repository/TattooRepository.cpp
        tests/native/NativeSlotWorkflowModelTests.cpp
    )
    target_include_directories(NativeSlotWorkflowModelTests PRIVATE src)
    target_link_libraries(NativeSlotWorkflowModelTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME NativeSlotWorkflowModelTests COMMAND NativeSlotWorkflowModelTests)

    add_executable(ActorTargetProviderTests
        src/native/ActorTargetProvider.cpp
        tests/native/ActorTargetProviderTests.cpp
    )
    target_include_directories(ActorTargetProviderTests PRIVATE src)
    target_link_libraries(ActorTargetProviderTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME ActorTargetProviderTests COMMAND ActorTargetProviderTests)

    add_executable(NearbyActorProviderTests
        src/native/NearbyActorProvider.cpp
        tests/native/NearbyActorProviderTests.cpp
    )
    target_include_directories(NearbyActorProviderTests PRIVATE src)
    target_link_libraries(NearbyActorProviderTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME NearbyActorProviderTests COMMAND NearbyActorProviderTests)

    add_executable(LoadedActorProviderTests
        src/native/LoadedActorProvider.cpp
        tests/native/LoadedActorProviderTests.cpp
    )
    target_include_directories(LoadedActorProviderTests PRIVATE src)
    target_link_libraries(LoadedActorProviderTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME LoadedActorProviderTests COMMAND LoadedActorProviderTests)

    add_executable(NativeSlotWorkflowRuntimeTests
        src/native/NativeSlotWorkflowRuntime.cpp
        src/native/CatalogPreviewModel.cpp
        src/native/NativeSlotWorkflowModel.cpp
        src/native/NativeCatalogBrowserModel.cpp
        src/repository/TattooRepository.cpp
        tests/native/NativeSlotWorkflowRuntimeTests.cpp
    )
    target_include_directories(NativeSlotWorkflowRuntimeTests PRIVATE src)
    target_link_libraries(NativeSlotWorkflowRuntimeTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME NativeSlotWorkflowRuntimeTests COMMAND NativeSlotWorkflowRuntimeTests)

    add_executable(NativeMenuTests
        src/native/NativeMenu.cpp
        tests/native/NativeMenuTests.cpp
    )
    target_include_directories(NativeMenuTests PRIVATE src)
    add_test(NAME NativeMenuTests COMMAND NativeMenuTests)

    add_executable(FlickLauncherTests
        src/native/FlickLauncher.cpp
        tests/native/FlickLauncherTests.cpp
    )
    target_include_directories(FlickLauncherTests PRIVATE src)
    add_test(NAME FlickLauncherTests COMMAND FlickLauncherTests)

    add_library(RecordingMenuFramework SHARED tests/support/RecordingMenuFramework.cpp)
    set_target_properties(RecordingMenuFramework PROPERTIES OUTPUT_NAME "SKSEMenuFramework")

    add_executable(OfficialMenuFrameworkAdapterTests
        src/textures/TextureResolver.cpp
        src/runtime/LanguageSetting.cpp
        src/native/OfficialMenuFrameworkAdapter.cpp
        src/native/LauncherHotkeyPresentation.cpp
        src/integrations/KeybindConflictBridge.cpp
        src/native/CatalogPreviewModel.cpp
        src/runtime/HotkeyBinding.cpp
        src/runtime/ThumbnailBackgroundSetting.cpp
        src/runtime/ThumbnailCacheSetting.cpp
        src/runtime/LivePreviewSetting.cpp
        src/runtime/ThumbnailTierSetting.cpp
        src/runtime/TattoosPerRowSetting.cpp
        src/runtime/MenuSideSetting.cpp
        src/runtime/PluginConfigFile.cpp
        src/native/NativeCatalogBrowserModel.cpp
        src/native/NativeSlotWorkflowModel.cpp
        src/native/NativeSlotWorkflowRuntime.cpp
        src/native/NativeThumbnailController.cpp
        src/native/NativeThumbnailRuntime.cpp
        src/native/NativeAssetAuditRuntime.cpp
        src/reactive/ReactiveTattooEvaluator.cpp
        src/reactive/ReactiveSlotStore.cpp
        src/reactive/ReactiveTattooCoordinator.cpp
        src/repository/TattooAssetAuditor.cpp
        src/repository/TattooRepository.cpp
        tests/native/OfficialMenuFrameworkAdapterTests.cpp
    )
    target_include_directories(OfficialMenuFrameworkAdapterTests PRIVATE src include)
    target_compile_definitions(OfficialMenuFrameworkAdapterTests PRIVATE
        SLAVETATSUI_VERSION="${PROJECT_VERSION}"
        SLAVETATSUI_GIT_REVISION="${SLAVETATSUI_GIT_REVISION}"
        SLAVETATSUI_TRANSLATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resources/translations"
    )
    target_link_libraries(OfficialMenuFrameworkAdapterTests PRIVATE CommonLibSSE::CommonLibSSE nlohmann_json::nlohmann_json SlaveTatsUILocalization RecordingMenuFramework KeybindInspector::Core)
    if(MSVC)
        target_compile_options(OfficialMenuFrameworkAdapterTests PRIVATE /utf-8)
    endif()
    add_test(NAME OfficialMenuFrameworkAdapterTests COMMAND OfficialMenuFrameworkAdapterTests)

    add_executable(LauncherHotkeyPresentationTests
        tests/native/LauncherHotkeyPresentationTests.cpp
        src/native/LauncherHotkeyPresentation.cpp
        src/integrations/KeybindConflictBridge.cpp
    )
    target_include_directories(LauncherHotkeyPresentationTests PRIVATE src include)
    target_link_libraries(LauncherHotkeyPresentationTests PRIVATE KeybindInspector::Core)
    if(MSVC)
        target_compile_options(LauncherHotkeyPresentationTests PRIVATE /utf-8)
    endif()
    add_test(NAME LauncherHotkeyPresentationTests COMMAND LauncherHotkeyPresentationTests)

    add_executable(SlaveTatsUICoreTests
        src/core/SlaveTatsService.cpp
        tests/core/SlaveTatsServiceTests.cpp
    )
    target_include_directories(SlaveTatsUICoreTests PRIVATE src)
    add_test(NAME SlaveTatsUICoreTests COMMAND SlaveTatsUICoreTests)

    add_executable(TattooLoadoutPlannerTests
        src/core/TattooLoadoutPlanner.cpp
        tests/core/TattooLoadoutPlannerTests.cpp
    )
    target_include_directories(TattooLoadoutPlannerTests PRIVATE src)
    add_test(NAME TattooLoadoutPlannerTests COMMAND TattooLoadoutPlannerTests)

    add_executable(TattooLoadoutOrchestrationTests
        src/runtime/TattooLoadoutOrchestration.cpp
        tests/runtime/TattooLoadoutOrchestrationTests.cpp
    )
    target_include_directories(TattooLoadoutOrchestrationTests PRIVATE src)
    add_test(NAME TattooLoadoutOrchestrationTests COMMAND TattooLoadoutOrchestrationTests)

    add_executable(OverlaySlotConfigurationTests
        src/runtime/OverlaySlotConfiguration.cpp
        tests/runtime/OverlaySlotConfigurationTests.cpp
    )
    target_include_directories(OverlaySlotConfigurationTests PRIVATE src)
    add_test(NAME OverlaySlotConfigurationTests COMMAND OverlaySlotConfigurationTests)

    add_executable(SlaveTatsAlphaTests
        tests/runtime/SlaveTatsAlphaTests.cpp
    )
    target_include_directories(SlaveTatsAlphaTests PRIVATE src)
    add_test(NAME SlaveTatsAlphaTests COMMAND SlaveTatsAlphaTests)

    add_test(
        NAME SlaveTatsApplyUpgradePolicyTests
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/SlaveTatsNgApiAdapter.cpp
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/VerifySlaveTatsApplyUpgradePolicy.cmake
    )

    add_executable(AppliedTattooHandleMembershipTests
        tests/runtime/AppliedTattooHandleMembershipTests.cpp
    )
    target_include_directories(AppliedTattooHandleMembershipTests PRIVATE src)
    add_test(
        NAME AppliedTattooHandleMembershipTests
        COMMAND AppliedTattooHandleMembershipTests
    )

    add_executable(UpdateTattooAppearanceOrchestrationTests
        src/runtime/UpdateTattooAppearanceOrchestration.cpp
        tests/runtime/UpdateTattooAppearanceOrchestrationTests.cpp
    )
    target_include_directories(UpdateTattooAppearanceOrchestrationTests PRIVATE src)
    add_test(
        NAME UpdateTattooAppearanceOrchestrationTests
        COMMAND UpdateTattooAppearanceOrchestrationTests
    )

    add_executable(SlaveTatsRuntimeAppearanceTests
        src/core/TattooLoadoutPlanner.cpp
        src/runtime/CatalogPreviewRuntimeSession.cpp
        src/runtime/CatalogPreviewVisualSession.cpp
        src/textures/TextureResolver.cpp
        src/runtime/OverlaySlotConfiguration.cpp
        src/runtime/SlaveTatsNgApiAdapter.cpp
        src/runtime/SlaveTatsRuntime.cpp
        src/runtime/TattooLoadoutOrchestration.cpp
        src/runtime/UpdateTattooAppearanceOrchestration.cpp
        tests/runtime/SlaveTatsRuntimeAppearanceTests.cpp
    )
    target_include_directories(SlaveTatsRuntimeAppearanceTests PRIVATE src include)
    target_link_libraries(SlaveTatsRuntimeAppearanceTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(
        NAME SlaveTatsRuntimeAppearanceTests
        COMMAND SlaveTatsRuntimeAppearanceTests
    )

    add_executable(ApplicationRuntimeTests
        src/core/TattooLoadoutPlanner.cpp
        src/runtime/CatalogPreviewRuntimeSession.cpp
        src/runtime/CatalogPreviewVisualSession.cpp
        src/textures/TextureResolver.cpp
        src/runtime/ApplicationRuntime.cpp
        src/runtime/OverlaySlotConfiguration.cpp
        src/runtime/SlaveTatsNgApiAdapter.cpp
        src/runtime/SlaveTatsRuntime.cpp
        src/runtime/TattooLoadoutOrchestration.cpp
        src/runtime/UpdateTattooAppearanceOrchestration.cpp
        src/core/SlaveTatsService.cpp
        tests/runtime/ApplicationRuntimeTests.cpp
    )
    target_include_directories(ApplicationRuntimeTests PRIVATE src include)
    target_link_libraries(ApplicationRuntimeTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME ApplicationRuntimeTests COMMAND ApplicationRuntimeTests)

    add_executable(SlaveTatsNgInterfaceTests
        tests/runtime/SlaveTatsNgInterfaceTests.cpp
    )
    target_include_directories(SlaveTatsNgInterfaceTests PRIVATE src include)
    target_link_libraries(SlaveTatsNgInterfaceTests PRIVATE CommonLibSSE::CommonLibSSE)
    add_test(NAME SlaveTatsNgInterfaceTests COMMAND SlaveTatsNgInterfaceTests)

    add_executable(JContainersMiniTests
        tests/runtime/JContainersMiniTests.cpp
    )
    target_include_directories(JContainersMiniTests PRIVATE tests/support include)
    add_test(NAME JContainersMiniTests COMMAND JContainersMiniTests)

    add_executable(TattooSourceScannerTests
        src/repository/TattooSourceScanner.cpp
        tests/repository/TattooSourceScannerTests.cpp
    )
    target_include_directories(TattooSourceScannerTests PRIVATE src)
    add_test(NAME TattooSourceScannerTests COMMAND TattooSourceScannerTests)

    add_executable(ExactStreamReaderTests
        tests/textures/ExactStreamReaderTests.cpp
    )
    target_include_directories(ExactStreamReaderTests PRIVATE src)
    add_test(NAME ExactStreamReaderTests COMMAND ExactStreamReaderTests)

    add_executable(TattooSourceParserTests
        src/repository/TattooSourceParser.cpp
        tests/repository/TattooSourceParserTests.cpp
    )
    target_include_directories(TattooSourceParserTests PRIVATE src)
    target_link_libraries(TattooSourceParserTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME TattooSourceParserTests COMMAND TattooSourceParserTests)

    add_executable(TattooRepositoryTests
        src/repository/TattooRepository.cpp
        tests/repository/TattooRepositoryTests.cpp
    )
    target_include_directories(TattooRepositoryTests PRIVATE src)
    add_test(NAME TattooRepositoryTests COMMAND TattooRepositoryTests)

    add_executable(TattooCatalogLoaderTests
        src/repository/TattooCatalogLoader.cpp
        src/repository/TattooRepository.cpp
        src/repository/TattooSourceParser.cpp
        src/repository/TattooSourceScanner.cpp
        tests/repository/TattooCatalogLoaderTests.cpp
    )
    target_include_directories(TattooCatalogLoaderTests PRIVATE src)
    target_link_libraries(TattooCatalogLoaderTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME TattooCatalogLoaderTests COMMAND TattooCatalogLoaderTests)

    add_executable(TattooCatalogStoreTests
        src/repository/TattooCatalogLoader.cpp
        src/repository/TattooCatalogStore.cpp
        src/repository/TattooRepository.cpp
        src/repository/TattooSourceParser.cpp
        src/repository/TattooSourceScanner.cpp
        tests/repository/TattooCatalogStoreTests.cpp
    )
    target_include_directories(TattooCatalogStoreTests PRIVATE src)
    target_link_libraries(TattooCatalogStoreTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME TattooCatalogStoreTests COMMAND TattooCatalogStoreTests)

    add_executable(TattooAssetAuditorTests
        src/repository/TattooAssetAuditor.cpp
        src/repository/TattooRepository.cpp
        src/textures/TextureResolver.cpp
        tests/repository/TattooAssetAuditorTests.cpp
    )
    target_include_directories(TattooAssetAuditorTests PRIVATE src)
    add_test(NAME TattooAssetAuditorTests COMMAND TattooAssetAuditorTests)

    add_executable(NativeAssetAuditRuntimeTests
        src/native/NativeAssetAuditRuntime.cpp
        src/repository/TattooAssetAuditor.cpp
        src/repository/TattooRepository.cpp
        src/textures/TextureResolver.cpp
        tests/native/NativeAssetAuditRuntimeTests.cpp
    )
    target_include_directories(NativeAssetAuditRuntimeTests PRIVATE src)
    add_test(NAME NativeAssetAuditRuntimeTests COMMAND NativeAssetAuditRuntimeTests)
    set_tests_properties(NativeAssetAuditRuntimeTests PROPERTIES TIMEOUT 30)

    add_executable(ReactiveTattooTests
        src/reactive/ReactiveTattooEvaluator.cpp
        src/reactive/ReactiveSlotStore.cpp
        src/reactive/ReactiveTattooCoordinator.cpp
        tests/reactive/ReactiveTattooTests.cpp
    )
    target_include_directories(ReactiveTattooTests PRIVATE src)
    target_link_libraries(ReactiveTattooTests PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME ReactiveTattooTests COMMAND ReactiveTattooTests)
    set_tests_properties(ReactiveTattooTests PROPERTIES TIMEOUT 30)

    add_executable(TextureResolverTests
        src/textures/TextureResolver.cpp
        tests/textures/TextureResolverTests.cpp
    )
    target_include_directories(TextureResolverTests PRIVATE src)
    add_test(NAME TextureResolverTests COMMAND TextureResolverTests)

    add_executable(TextureCacheTests
        tests/textures/TextureCacheTests.cpp
    )
    target_include_directories(TextureCacheTests PRIVATE src)
    add_test(NAME TextureCacheTests COMMAND TextureCacheTests)

    add_executable(TextureManagerTests
        tests/textures/TextureManagerTests.cpp
        src/textures/TextureResolver.cpp
    )
    target_include_directories(TextureManagerTests PRIVATE src)
    add_test(NAME TextureManagerTests COMMAND TextureManagerTests)

    add_executable(DdsDecoderTests
        tests/textures/DdsDecoderTests.cpp
        src/textures/DdsDecoder.cpp
    )
    target_include_directories(DdsDecoderTests PRIVATE src)
    target_link_libraries(DdsDecoderTests PRIVATE Microsoft::DirectXTex)
    add_test(NAME DdsDecoderTests COMMAND DdsDecoderTests)

    add_executable(D3D11TextureUploaderTests
        tests/textures/D3D11TextureUploaderTests.cpp
        src/textures/D3D11TextureUploader.cpp
        src/textures/DdsDecoder.cpp
    )
    target_include_directories(D3D11TextureUploaderTests PRIVATE src)
    target_link_libraries(D3D11TextureUploaderTests PRIVATE Microsoft::DirectXTex d3d11)
    add_test(NAME D3D11TextureUploaderTests COMMAND D3D11TextureUploaderTests)

    add_executable(D3D11TextureManagerTests
        tests/textures/D3D11TextureManagerTests.cpp
        src/textures/D3D11TextureManager.cpp
        src/textures/D3D11TextureUploader.cpp
        src/textures/DdsDecoder.cpp
        src/textures/TextureResolver.cpp
    )
    target_include_directories(D3D11TextureManagerTests PRIVATE src)
    target_link_libraries(D3D11TextureManagerTests PRIVATE Microsoft::DirectXTex d3d11)
    add_test(NAME D3D11TextureManagerTests COMMAND D3D11TextureManagerTests)

    add_executable(HotkeyConflictBridgeTests
        tests/integrations/HotkeyConflictBridgeTests.cpp
        src/integrations/KeybindConflictBridge.cpp
    )
    target_include_directories(HotkeyConflictBridgeTests PRIVATE src include)
    target_link_libraries(HotkeyConflictBridgeTests PRIVATE KeybindInspector::Core)
    if(MSVC)
        target_compile_options(HotkeyConflictBridgeTests PRIVATE /utf-8)
    endif()
    add_test(NAME HotkeyConflictBridgeTests COMMAND HotkeyConflictBridgeTests)

    add_executable(PerformanceBenchmarks
        tests/benchmarks/PerformanceBenchmarks.cpp
        src/core/TattooLoadoutPlanner.cpp
        src/native/NativeCatalogBrowserModel.cpp
        src/native/NativeThumbnailController.cpp
        src/reactive/ReactiveSlotStore.cpp
        src/reactive/ReactiveTattooEvaluator.cpp
        src/repository/TattooAssetAuditor.cpp
        src/repository/TattooRepository.cpp
        src/repository/TattooSourceParser.cpp
        src/runtime/FavoriteStore.cpp
        src/runtime/PluginConfigFile.cpp
        src/runtime/RecentTattooStore.cpp
        src/textures/TextureResolver.cpp
        src/textures/ThumbnailDiskCache.cpp
    )
    target_include_directories(PerformanceBenchmarks PRIVATE src)
    target_link_libraries(PerformanceBenchmarks PRIVATE nlohmann_json::nlohmann_json SlaveTatsUILocalization)
    if(MSVC)
        target_compile_options(PerformanceBenchmarks PRIVATE /utf-8)
    endif()
endif()
