cmake_minimum_required(VERSION 3.24)
project(HologramD3D11 VERSION 2.0.0 LANGUAGES C CXX RC)

if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use the MSVC x64 toolchain.")
endif()

set(RAINMETER_SDK "${CMAKE_CURRENT_SOURCE_DIR}/vendor/rainmeter"
    CACHE PATH "Rainmeter API directory")

file(GLOB sdk_bins "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")
find_program(FXC fxc HINTS
    ${sdk_bins}
    "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    "$ENV{WindowsSdkDir}/bin/$ENV{WindowsSDKVersion}/x64" REQUIRED)

# Distribute the MIT attribution alongside the HLSL adaptation.
configure_file(vendor/living-ascii/LICENSE "${CMAKE_CURRENT_BINARY_DIR}/living-ascii-LICENSE.txt" COPYONLY)
set(shader_headers)
set(HOLOGRAM_MAX_SKIN_JOINTS 1024)
foreach(entry IN ITEMS vsMain psMain psTransparent psResolveTransparency gsWire gsPoint vsCompose psCompose psArea psAreaLinear psFxaa psTaa psAccumulate psBloom psCells psAscii psClassic psMask psMaskFxaa)
    string(SUBSTRING "${entry}" 0 2 stage)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h")
    add_custom_command(
        OUTPUT "${header}"
        COMMAND "${FXC}" /nologo /O3 /D "MAX_SKIN_JOINTS=${HOLOGRAM_MAX_SKIN_JOINTS}" /T "${stage}_5_0" /E "${entry}"
            /Fh "${header}" /Vn "${entry}Code"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.hlsl"
        DEPENDS shaders/scene.hlsl shaders/ascii_standard.hlsli shaders/pixel_fonts.hlsli VERBATIM)
    list(APPEND shader_headers "${header}")
endforeach()

foreach(entry IN ITEMS EdgesColor2x2CS ComputeDispatchArgsCS ProcessCandidatesCS DeferredColorApply2x2CS)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h")
    add_custom_command(
        OUTPUT "${header}"
        COMMAND "${FXC}" /nologo /O3 /T cs_5_0 /E "${entry}"
            /Fh "${header}" /Vn "${entry}Code"
            "${CMAKE_CURRENT_SOURCE_DIR}/vendor/cmaa2/CMAA2.hlsl"
        DEPENDS vendor/cmaa2/CMAA2.hlsl VERBATIM)
    list(APPEND shader_headers "${header}")
endforeach()

foreach(entry IN ITEMS psSmaaEdge psSmaaWeight psSmaaBlend)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${entry}.h")
    add_custom_command(
        OUTPUT "${header}"
        COMMAND "${FXC}" /nologo /O3 /T ps_5_0 /E "${entry}"
            /Fh "${header}" /Vn "${entry}Code"
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/smaa_pass.hlsl"
        DEPENDS shaders/smaa_pass.hlsl vendor/smaa/SMAA.hlsl VERBATIM)
    list(APPEND shader_headers "${header}")
endforeach()

configure_file(src/version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/version.rc" @ONLY)

add_library(HologramD3D11 SHARED
    "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
    src/plugin.cpp src/renderer.cpp src/model.cpp src/settings.cpp src/panel.cpp
    src/assets.cpp src/blend.cpp src/stl.cpp src/import_ufbx.cpp src/environment.cpp src/environment_exr.cpp
    vendor/ufbx/ufbx.c vendor/tinyexr/miniz.c vendor/meshoptimizer/simplifier.cpp ${shader_headers})
target_include_directories(HologramD3D11 PRIVATE "${RAINMETER_SDK}" "${CMAKE_CURRENT_BINARY_DIR}" vendor/cgltf vendor/ufbx vendor/tinyexr vendor/meshoptimizer vendor/smaa)
target_compile_features(HologramD3D11 PRIVATE cxx_std_20)
target_compile_definitions(HologramD3D11 PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 MAX_SKIN_JOINTS=${HOLOGRAM_MAX_SKIN_JOINTS})
target_compile_options(HologramD3D11 PRIVATE /W4 /permissive- /utf-8 /EHsc /MP)
target_link_options(HologramD3D11 PRIVATE /Brepro)
target_link_libraries(HologramD3D11 PRIVATE "${RAINMETER_SDK}/x64/Rainmeter.lib"
    d3d11 dxgi dcomp dwmapi comctl32 comdlg32 shell32 ole32 windowscodecs gdi32 crypt32)
set_source_files_properties(vendor/ufbx/ufbx.c vendor/tinyexr/miniz.c vendor/meshoptimizer/simplifier.cpp PROPERTIES COMPILE_OPTIONS "/W0")
set_property(TARGET HologramD3D11 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(HologramMonitor tests/monitor.cpp)
target_compile_features(HologramMonitor PRIVATE cxx_std_20)
target_compile_definitions(HologramMonitor PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(HologramMonitor PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(HologramMonitor PRIVATE d3d11 dxgi gdi32)
set_property(TARGET HologramMonitor PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(HologramCompositor tests/compositor.cpp)
target_compile_features(HologramCompositor PRIVATE cxx_std_20)
target_compile_definitions(HologramCompositor PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00)
target_compile_options(HologramCompositor PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(HologramCompositor PRIVATE dwmapi gdi32)
set_property(TARGET HologramCompositor PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(HologramAssetsTest tests/assets.cpp src/assets.cpp)
target_include_directories(HologramAssetsTest PRIVATE src)
target_compile_features(HologramAssetsTest PRIVATE cxx_std_20)
target_compile_definitions(HologramAssetsTest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    MAX_SKIN_JOINTS=${HOLOGRAM_MAX_SKIN_JOINTS})
target_compile_options(HologramAssetsTest PRIVATE /W4 /permissive- /utf-8 /EHsc)
target_link_libraries(HologramAssetsTest PRIVATE ole32 windowscodecs crypt32)
set_property(TARGET HologramAssetsTest PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
