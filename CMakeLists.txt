cmake_minimum_required(VERSION 3.25)
project(SmokeFish VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SMOKES_BUILD_TESTS "Build Catch2 unit tests" ON)
option(SMOKES_USE_MKL "Enable Intel MKL BLAS backend for Eigen" OFF)

include(FetchContent)

FetchContent_Declare(
    eigen
    GIT_REPOSITORY https://gitlab.com/libeigen/eigen.git
    GIT_TAG 3.4.0
    GIT_SHALLOW TRUE
)
set(EIGEN_BUILD_DOC OFF CACHE BOOL "" FORCE)
set(EIGEN_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(eigen)

FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(minhook)
if(NOT TARGET minhook)
    add_library(minhook STATIC
        ${minhook_SOURCE_DIR}/src/buffer.c
        ${minhook_SOURCE_DIR}/src/hook.c
        ${minhook_SOURCE_DIR}/src/trampoline.c
        ${minhook_SOURCE_DIR}/src/hde/hde64.c
    )
    target_include_directories(minhook PUBLIC ${minhook_SOURCE_DIR}/include)
endif()

add_library(SmokesWarnings INTERFACE)
if(MSVC)
    target_compile_options(SmokesWarnings INTERFACE /W4 /WX /permissive- /arch:AVX2 /Zc:__cplusplus /external:anglebrackets /external:W0)
else()
    target_compile_options(SmokesWarnings INTERFACE -Wall -Wextra -Werror -mavx2)
endif()

if(SMOKES_USE_MKL)
    find_package(MKL CONFIG REQUIRED)
    target_compile_definitions(SmokesWarnings INTERFACE EIGEN_USE_MKL_ALL)
    target_link_libraries(SmokesWarnings INTERFACE MKL::MKL)
endif()

add_library(SmokesCore STATIC
    src/Optimizer/GaussianProcess.cpp
    src/Optimizer/Acquisition.cpp
    src/Optimizer/GrenadeSim.cpp
    src/Optimizer/SmokeOptimizer.cpp
    src/Optimizer/ParallelSearch.cpp
    src/Map/MapGeometry.cpp
    src/Commands/ChatRouter.cpp
    src/Core/SafetyGate.cpp
    src/Game/Offsets.cpp
    src/Game/TrialController.cpp
    src/Game/Interfaces.cpp
    src/Game/CreateMoveHook.cpp
)
target_include_directories(SmokesCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(SmokesCore PUBLIC Eigen3::Eigen minhook SmokesWarnings)

add_library(SmokeFish SHARED
    src/Smokes.cpp
    src/Game/Dx11LogoOverlay.cpp
)
target_link_libraries(SmokeFish PRIVATE SmokesCore d3d11 dxgi d3dcompiler)

add_executable(SmokeFishInjector
    tools/Injector/Main.cpp
)
target_link_libraries(SmokeFishInjector PRIVATE SmokesCore)

add_executable(SmokeFishMapBuilder
    tools/MapBuilder/Main.cpp
)
target_link_libraries(SmokeFishMapBuilder PRIVATE SmokesCore)

add_executable(SmokeFishCalibrateSim
    tools/CalibrateSim/Main.cpp
)
target_link_libraries(SmokeFishCalibrateSim PRIVATE SmokesCore)

add_library(SmokeFishAuditLib STATIC
    tools/Audit/LandmarkProbe.cpp
    tools/Audit/AuditChecks.cpp
    tools/Audit/ReplayRunner.cpp
    tools/Audit/ReportWriters.cpp
)
target_include_directories(SmokeFishAuditLib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools/Audit)
target_link_libraries(SmokeFishAuditLib PUBLIC SmokesCore)

add_executable(SmokeFishAudit
    tools/Audit/Main.cpp
)
target_link_libraries(SmokeFishAudit PRIVATE SmokeFishAuditLib)

if(SMOKES_BUILD_TESTS)
    enable_testing()
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.7.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(Catch2)

    add_executable(SmokeFishTests
        tests/TypesTests.cpp
        tests/GaussianProcessTests.cpp
        tests/GrenadeSimTests.cpp
        tests/SmokeOptimizerTests.cpp
        tests/MapGeometryTests.cpp
        tests/MapCalibrationTests.cpp
        tests/ChatRouterTests.cpp
        tests/CoreAndScannerTests.cpp
        tests/TrialControllerTests.cpp
        tests/SolverBenchmarkTests.cpp
        tests/AuditFrameworkTests.cpp
    )
    target_link_libraries(SmokeFishTests PRIVATE SmokesCore SmokeFishAuditLib Catch2::Catch2WithMain)
    include(CTest)
    include(Catch)
    catch_discover_tests(SmokeFishTests)
endif()
