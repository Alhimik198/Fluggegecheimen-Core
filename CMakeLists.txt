cmake_minimum_required(VERSION 3.23)

project(
    Fluggegecheimen
    VERSION 1.13.0
    DESCRIPTION "Procedural 3D mesh destruction and tree felling SKSE64 plugin for Skyrim SE/AE"
    LANGUAGES CXX RC
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # Keep the build machine's folders out of the DLL (std::source_location / __FILE__ in log messages)
    cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH _src_parent)
    cmake_path(NATIVE_PATH _src_parent _src_parent)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/d1trimfile:${_src_parent}>")
endif()

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BUILD_TESTS "Build standalone C++23 geometry and rules unit tests" ON)
option(FLUGGEGECHEIMEN_BUILD_FULL "Also build Fluggegecheimen.dll (engine + built-in settings panel; no longer released)" OFF)
option(FLUGGEGECHEIMEN_BUILD_PLUGIN "Build Fluggegecheimen SKSE DLL plugin" ON)

set(COMMONLIB_SSE_FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/../CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG v4.39.3 with patches/CommonLibSSE-NG-4.39.3.patch")
set(DEPLOY_DIR_SE "" CACHE PATH "Optional: SKSE/Plugins folder of a mod to copy the build to")
set(DEPLOY_DIR_AE "" CACHE PATH "Optional: SKSE/Plugins folder of a mod to copy the build to")
# FluggegecheimenCore (framework build: no settings panel) is built from the same sources
set(DEPLOY_CORE_DIR_SE "" CACHE PATH "Optional: SKSE/Plugins folder of a mod to copy the build to")
set(DEPLOY_CORE_DIR_AE "" CACHE PATH "Optional: SKSE/Plugins folder of a mod to copy the build to")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/Version.h"
    @ONLY
)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    @ONLY
)

# ---------------------------------------------------------------------------
# Pure C++23 Geometry + Rules Static Library (shared by Plugin & Unit Tests)
# ---------------------------------------------------------------------------
set(CORE_SOURCES
    src/Geometry/BreakSurface.cpp
    src/Geometry/PieceSplitter.cpp
    src/Geometry/ConvexHull.cpp
    src/Geometry/PlaneSlicer.cpp
    src/Geometry/FracturePlanner.cpp
    src/Geometry/BranchSplitter.cpp
    src/Geometry/MeshDent.cpp
    src/Geometry/LandMesh.cpp
    src/ThirdParty/IFol/Analysis.cpp
    src/ThirdParty/IFol/Alpha.cpp
    src/Config/Config.cpp
    src/Config/SettingsTable.cpp
    src/Destruction/ObjectClassifier.cpp
)

set(CORE_HEADERS
    src/Geometry/Math3D.h
    src/Geometry/RawMesh.h
    src/Geometry/BreakSurface.h
    src/Geometry/PieceSplitter.h
    src/Geometry/ConvexHull.h
    src/Geometry/FlatMap.h
    src/Geometry/PlaneSlicer.h
    src/Geometry/LandMesh.h
    src/Geometry/FloorGuard.h
    src/Geometry/GearDentShape.h
    src/Geometry/FracturePlanner.h
    src/Geometry/BranchSplitter.h
    src/ThirdParty/IFol/Analysis.h
    src/ThirdParty/IFol/Alpha.h
    src/Config/Config.h
    src/Config/SettingsTable.h
    src/Destruction/ObjectClassifier.h
    src/Destruction/StructureGroups.h
)

add_library(FgGeometry STATIC ${CORE_SOURCES} ${CORE_HEADERS})
target_include_directories(FgGeometry PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/include"
)
if(MSVC)
    target_compile_options(FgGeometry PUBLIC /utf-8 /EHsc /permissive- /W4 /wd4100 /wd4201)
endif()

# ---------------------------------------------------------------------------
# Standalone C++23 Unit Tests
# ---------------------------------------------------------------------------
if(BUILD_TESTS)
    add_executable(FluggegecheimenTests tests/test_main.cpp)
    target_link_libraries(FluggegecheimenTests PRIVATE FgGeometry)
    target_include_directories(FluggegecheimenTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}/include"
    )
    if(MSVC)
        target_compile_options(FluggegecheimenTests PRIVATE /utf-8 /EHsc /permissive- /W4)
    endif()
    enable_testing()
    add_test(NAME FluggegecheimenUnitTests COMMAND FluggegecheimenTests)
endif()

# ---------------------------------------------------------------------------
# SKSE64 Plugin DLL (CommonLibSSE-NG-mit SE 1.5.97 + AE 1.6.1170)
# ---------------------------------------------------------------------------
if(FLUGGEGECHEIMEN_BUILD_PLUGIN)
    set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
    set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
    set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
    set(SKSE_SUPPORT_XBYAK ON CACHE BOOL "" FORCE)

    # Save and restore BUILD_TESTS around CommonLibSSE-NG so its Catch2 tests aren't triggered
    set(_saved_build_tests ${BUILD_TESTS})
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${COMMONLIB_SSE_FOLDER}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/clib-build" EXCLUDE_FROM_ALL)
    include("${COMMONLIB_SSE_FOLDER}/cmake/CommonLibSSE.cmake")
    set(BUILD_TESTS ${_saved_build_tests} CACHE BOOL "" FORCE)

    find_package(spdlog CONFIG REQUIRED)
    find_package(imgui CONFIG REQUIRED)

    set(PLUGIN_COMMON_SOURCES
        src/Plugin.cpp
        src/API/PluginAPI.cpp
        src/API/PapyrusAPI.cpp
        src/Engine/PlantTrimmer.cpp
        src/Destruction/PersistenceStore.cpp
        src/Destruction/HitDetector.cpp
        src/Destruction/DestructionController.cpp
        src/Destruction/BreakHighlighter.cpp
        src/Destruction/ElementEffects.cpp
        src/Destruction/GearDamage.cpp
        src/Destruction/GearVisuals.cpp
        src/Engine/MeshExtractor.cpp
        src/Engine/RuntimeMeshBuilder.cpp
        src/Engine/GroundDents.cpp
        src/Engine/LandDecals.cpp
        src/Engine/RenderHook.cpp
        src/Engine/RenderHook.h
        src/Physics/HavokBridge.cpp
        src/Physics/ShardManager.cpp
        "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
        include/PCH.h
        include/FluggegecheimenAPI.h
        src/Plugin.h
        src/API/PluginAPI.h
        src/API/PapyrusAPI.h
        src/Engine/PlantTrimmer.h
        src/Destruction/PersistenceStore.h
        src/Destruction/HitDetector.h
        src/Destruction/DestructionController.h
        src/Destruction/ElementEffects.h
        src/Destruction/GearDamage.h
        src/Destruction/GearVisuals.h
        src/Engine/MeshExtractor.h
        src/Engine/RuntimeMeshBuilder.h
        src/Physics/HavokBridge.h
        src/Physics/ShardManager.h
    )
    set(PLUGIN_UI_SOURCES
        src/UI/Dx11ImGuiBackend.cpp
        src/UI/SettingsOverlay.cpp
        src/UI/Dx11ImGuiBackend.h
        src/UI/SettingsOverlay.h
    )

    # _target: DLL name; _full: ON = with the settings panel; _data: folder holding SKSE/Plugins/<_target>.ini/json;
    # _deploy_dirs: MO2 SKSE/Plugins folders
    function(fg_add_plugin _target _full _data)
        set(_srcs ${PLUGIN_COMMON_SOURCES})
        if(_full)
            list(APPEND _srcs ${PLUGIN_UI_SOURCES})
        endif()
        add_commonlibsse_plugin(${_target}
            NAME "${_target}"
            AUTHOR "Alhimik"
            VERSION "${PROJECT_VERSION}"
            USE_ADDRESS_LIBRARY
            SOURCES ${_srcs}
        )
        target_include_directories(${_target} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_BINARY_DIR}/include"
        )
        target_link_libraries(${_target} PRIVATE FgGeometry spdlog::spdlog d3d11.lib dxgi.lib d3dcompiler.lib)
        target_compile_definitions(${_target} PRIVATE FG_BASE_NAME="${_target}")
        if(_full)
            target_link_libraries(${_target} PRIVATE imgui::imgui)
            target_compile_definitions(${_target} PRIVATE FG_FULL=1)
        endif()
        target_precompile_headers(${_target} PRIVATE include/PCH.h)
        if(MSVC)
            target_compile_options(${_target} PRIVATE /utf-8 /EHsc /permissive- /Zc:preprocessor /bigobj /wd4100 /wd4201 /wd4324)
        endif()

        set(_ini "${CMAKE_CURRENT_SOURCE_DIR}/${_data}/SKSE/Plugins/${_target}.ini")
        set(_ovr "${CMAKE_CURRENT_SOURCE_DIR}/${_data}/SKSE/Plugins/${_target}_overrides.json")
        foreach(_dir ${ARGN})
            get_filename_component(_mod_root "${_dir}/../.." ABSOLUTE)
            if(_dir AND (EXISTS "${_mod_root}/.." OR EXISTS "${_dir}"))
                add_custom_command(TARGET ${_target} POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_dir}"
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${_target}>" "${_dir}/${_target}.dll"
                    COMMAND "${CMAKE_COMMAND}" -DSRC="${_ini}" -DDST="${_dir}/${_target}.ini" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyIfMissing.cmake"
                    COMMAND "${CMAKE_COMMAND}" -DSRC="${_ovr}" -DDST="${_dir}/${_target}_overrides.json" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyIfMissing.cmake"
                    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Data/Scripts" "${_mod_root}/Scripts"
                    COMMENT "Deploying ${_target} to ${_dir}"
                )
            endif()
        endforeach()
    endfunction()

    if(FLUGGEGECHEIMEN_BUILD_FULL)
        fg_add_plugin(Fluggegecheimen ON "Data" "${DEPLOY_DIR_AE}" "${DEPLOY_DIR_SE}")
    endif()
    fg_add_plugin(FluggegecheimenCore OFF "DataCore" "${DEPLOY_CORE_DIR_AE}" "${DEPLOY_CORE_DIR_SE}")
endif()
