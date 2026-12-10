cmake_minimum_required(VERSION 3.20)
project(ShengSound VERSION 1.0.0 LANGUAGES CXX)

if(NOT MSVC)
    message(FATAL_ERROR "请用 Visual Studio 的 MSVC 工具链构建（需要 Windows SDK）。")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 源码是 UTF-8（含中文注释/字符串），必须显式告诉 MSVC
add_compile_options(/utf-8 /W3)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# 目标架构检查：APO 必须与 audiodg.exe 架构一致（ARM64 设备上是 ARM64）
if(CMAKE_SYSTEM_PROCESSOR)
    message(STATUS "目标架构: ${CMAKE_SYSTEM_PROCESSOR} (可用 -A ARM64 指定)")
endif()

# ---------------------------------------------------------------------------
# 1) APO DLL（放 System32，由 audiodg 加载）
# ---------------------------------------------------------------------------
add_library(ShengSoundApo SHARED
    src/apo/apo.cpp
    src/apo/ShengSoundApo.def
)
target_include_directories(ShengSoundApo PRIVATE src/apo)
target_compile_definitions(ShengSoundApo PRIVATE
    UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(ShengSoundApo PRIVATE ole32 advapi32)
set_target_properties(ShengSoundApo PROPERTIES
    OUTPUT_NAME "ShengSoundApo"
    PREFIX ""
)

# ---------------------------------------------------------------------------
# 2) 界面程序（Win32，无第三方依赖）
# ---------------------------------------------------------------------------
add_executable(ShengSoundUI WIN32 src/ui/main.cpp)
target_include_directories(ShengSoundUI PRIVATE src/apo)
target_compile_definitions(ShengSoundUI PRIVATE
    UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(ShengSoundUI PRIVATE comctl32 gdi32 user32 shell32 advapi32 ole32 gdiplus)
set_target_properties(ShengSoundUI PROPERTIES OUTPUT_NAME "ShengSoundUI")

# ---------------------------------------------------------------------------
# 3) 离线自检工具（不依赖音频引擎，验证 DSP 与配置读取）
# ---------------------------------------------------------------------------
add_executable(ShengSoundSelfTest src/selftest/main.cpp)
target_include_directories(ShengSoundSelfTest PRIVATE src/apo)
target_compile_definitions(ShengSoundSelfTest PRIVATE
    UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(ShengSoundSelfTest PRIVATE ole32 advapi32)

# 便于直接拷贝产物
install(TARGETS ShengSoundApo ShengSoundUI ShengSoundSelfTest
        RUNTIME DESTINATION .)
