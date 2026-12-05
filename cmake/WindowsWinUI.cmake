# WinUI's XAML/MIDL pipeline is provided by MSBuild and the pinned NuGet SDK.
# cine_media and its tests remain normal CMake targets with no GUI dependency.
if(NOT MSVC OR NOT CMAKE_VS_MSBUILD_COMMAND)
    message(FATAL_ERROR "WinUI 3 requires MSVC and a Visual Studio generator. Use tools/build-winui.ps1 or cmake -G \"Visual Studio 16 2019\" -A x64 -T v142.")
endif()
if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19.29.30133)
    message(FATAL_ERROR "WinUI 3 requires Visual Studio 2019 16.11 or newer for C++20 coroutines. Update the v142 build tools.")
endif()
if(NOT FFMPEG_ROOT)
    message(FATAL_ERROR "Set FFMPEG_ROOT to an MSVC-compatible FFmpeg shared development installation.")
endif()
set(_winui_platform "${CMAKE_VS_PLATFORM_NAME}")
if(NOT _winui_platform MATCHES "^(x64|ARM64)$")
    message(FATAL_ERROR "The WinUI frontend supports x64 and ARM64.")
endif()
set(_winui_configuration "$<IF:$<CONFIG:Debug>,Debug,Release>")
set(_winui_output "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
# The frontend is a separate MSBuild invocation. Use the same compiler and SDK
# as cine_media, including when v142 is selected in Visual Studio 2022.
set(_winui_build_properties "/p:PlatformToolset=${CMAKE_VS_PLATFORM_TOOLSET}")
if(CMAKE_VS_PLATFORM_TOOLSET_VERSION)
    list(APPEND _winui_build_properties "/p:VCToolsVersion=${CMAKE_VS_PLATFORM_TOOLSET_VERSION}")
endif()
if(CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
    list(APPEND _winui_build_properties "/p:WindowsTargetPlatformVersion=${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
endif()
add_custom_target(cine_encoder ALL
    COMMAND "${CMAKE_VS_MSBUILD_COMMAND}" "${CMAKE_CURRENT_SOURCE_DIR}/app/winui/CineEncoder.vcxproj"
        /restore /m /nologo
        "/p:Configuration=${_winui_configuration}" "/p:Platform=${_winui_platform}"
        "/p:FFmpegRoot=${FFMPEG_ROOT}" "/p:CineMediaLibrary=$<TARGET_FILE:cine_media>"
        "/p:CineOutputDirectory=${_winui_output}"
        ${_winui_build_properties}
    DEPENDS cine_media
    COMMENT "Building native WinUI 3 frontend"
    VERBATIM USES_TERMINAL
)
install(DIRECTORY "${_winui_output}/" DESTINATION "${CMAKE_INSTALL_BINDIR}"
    PATTERN "obj" EXCLUDE PATTERN "*.pdb" EXCLUDE PATTERN "*.lib" EXCLUDE PATTERN "*.exp" EXCLUDE)
if(BUILD_TESTING)
    add_test(NAME winui_startup COMMAND "${_winui_output}/CineEncoder.exe" --smoke-test)
    add_test(NAME winui_queue_smoke COMMAND "${CMAKE_COMMAND}"
        "-DAPP=${_winui_output}/CineEncoder.exe"
        "-DFIXTURE_WRITER=$<TARGET_FILE:media_integration_tests>"
        "-DFIXTURE_ROOT=${CMAKE_CURRENT_BINARY_DIR}/winui-test-media/$<CONFIG>"
        -P "${CMAKE_CURRENT_LIST_DIR}/WinUIQueueSmoke.cmake")
    set_tests_properties(winui_startup winui_queue_smoke PROPERTIES
        LABELS "windows;gui" RESOURCE_LOCK winui_desktop)
    set_tests_properties(winui_startup PROPERTIES TIMEOUT 30)
    set_tests_properties(winui_queue_smoke PROPERTIES TIMEOUT 185)
    foreach(locale IN ITEMS de-DE nl ru-RU zh-CN zh-Hant-TW fr-FR)
        add_test(NAME winui_locale_${locale}
            COMMAND "${_winui_output}/CineEncoder.exe" "--smoke-locale=${locale}")
        set_tests_properties(winui_locale_${locale} PROPERTIES
            LABELS "windows;gui" RESOURCE_LOCK winui_desktop TIMEOUT 30)
    endforeach()
    add_test(NAME winui_output_naming COMMAND "${CMAKE_COMMAND}" -E env
        "CINE_WINUI_SCREENSHOT=${CMAKE_CURRENT_BINARY_DIR}/winui-output-naming-$<CONFIG>.png"
        "${_winui_output}/CineEncoder.exe" --smoke-locale=ru-RU)
    set_tests_properties(winui_output_naming PROPERTIES
        LABELS "windows;gui" RESOURCE_LOCK winui_desktop TIMEOUT 30)
endif()
