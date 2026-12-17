cmake_minimum_required(VERSION 3.20)
project(SCPGlobalOverlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SCP_FIREBASE_HOST "" CACHE STRING "Firebase RTDB hostname")
set(SCP_FIREBASE_ROOT "/scp_global" CACHE STRING "Firebase root path")
set(SCP_FIREBASE_API_KEY "" CACHE STRING "Firebase Web API key")
set(SCP_DISCORD_APP_ID "" CACHE STRING "Optional Discord RPC application ID")
set(SCP_OWNER_USER_ID "" CACHE STRING "Optional Roblox owner UserId")

add_executable(scp_global_overlay WIN32
    src/core/FirebaseTransport.cpp
    src/core/DiscordRpcClient.cpp
    src/tracking/PlayerTracker.cpp
    src/tracking/DxgiScreenCapture.cpp
    src/tracking/ScreenOcrTracker.cpp
    src/tracking/RobloxAccountDetector.cpp
    src/rp/ProximityManager.cpp
    src/render/BubbleAnimator.cpp
    src/render/BubbleRenderer.cpp
    src/window/RobloxTracker.cpp
    src/window/OverlayWindow.cpp
    src/main_overlay.cpp
    resources/app.rc
)

target_include_directories(scp_global_overlay PRIVATE src)
target_compile_definitions(scp_global_overlay PRIVATE
    SCP_FIREBASE_HOST="${SCP_FIREBASE_HOST}"
    SCP_FIREBASE_ROOT="${SCP_FIREBASE_ROOT}"
    SCP_FIREBASE_API_KEY="${SCP_FIREBASE_API_KEY}"
    SCP_DISCORD_APP_ID="${SCP_DISCORD_APP_ID}"
    SCP_OWNER_USER_ID="${SCP_OWNER_USER_ID}"
)

target_link_libraries(scp_global_overlay PRIVATE
    winhttp
    winmm
    d3d11
    dxgi
    dcomp
    d2d1
    dwrite
    dwmapi
    gdi32
    user32
    advapi32
    shell32
    ole32
    windowsapp
)

if(MSVC)
    target_compile_options(scp_global_overlay PRIVATE
        /utf-8 /W3 /EHsc
        $<$<CONFIG:Release>:/O2 /Ob2 /Oi /GL /GR- /GS /Brepro>
    )
    target_link_options(scp_global_overlay PRIVATE
        $<$<CONFIG:Release>:/LTCG /DEBUG:NONE /PDBALTPATH:none /Brepro /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT>
    )
endif()
