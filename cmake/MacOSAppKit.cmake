if(NOT CMAKE_OSX_DEPLOYMENT_TARGET VERSION_EQUAL "12.0")
    message(FATAL_ERROR "Set CMAKE_OSX_DEPLOYMENT_TARGET to 12.0 to build for macOS Monterey")
endif()
enable_language(OBJCXX)
foreach(framework AppKit UniformTypeIdentifiers AVKit AVFoundation CoreMedia CoreGraphics AudioToolbox)
    find_library(CINE_${framework}_FRAMEWORK ${framework})
    if(NOT CINE_${framework}_FRAMEWORK)
        message(FATAL_ERROR "${framework} was not found. Select a macOS SDK from Xcode.")
    endif()
    list(APPEND _macos_frameworks "${CINE_${framework}_FRAMEWORK}")
endforeach()

set(_macos_workspace_sources
    app/macos/Workspace/QueueWindowController.h
    app/macos/Workspace/QueueWindowController.mm
    app/macos/Workspace/QueueTable.h
    app/macos/Workspace/QueueTable.mm
    app/macos/Workspace/WorkspaceDivider.h
    app/macos/Workspace/WorkspaceDivider.mm
    app/macos/Workspace/QueueMenus.h
    app/macos/Workspace/QueueMenus.mm
    app/macos/Workspace/SourceInspector.h
    app/macos/Workspace/SourceInspector.mm
    app/macos/Workspace/MediaImport.h
    app/macos/Workspace/MediaImport.mm
    app/macos/Workspace/MediaPreview.h
    app/macos/Workspace/MediaPreview.mm
    app/macos/Workspace/PreviewVideoDecoder.cpp
    app/macos/Workspace/PresetBrowser.h
    app/macos/Workspace/PresetBrowser.mm
    app/macos/Workspace/ExportForm.h
    app/macos/Workspace/ExportForm.mm
    app/macos/Workspace/ExportSettingsStore.h
    app/macos/Workspace/ExportSettingsStore.mm
    app/macos/Workspace/BasicExportSettings.h
    app/macos/Workspace/BasicExportSettings.mm
    app/macos/Workspace/AdvancedExportSettings.h
    app/macos/Workspace/AdvancedExportSettings.mm
    app/macos/Diagnostics/EncodingLogWindow.h
    app/macos/Diagnostics/EncodingLogWindow.mm
)
add_executable(cine_encoder
    app/macos/Application/main.mm
    app/macos/Application/EncoderAppDelegate.h
    app/macos/Application/EncoderAppDelegate.mm
    ${_macos_workspace_sources}
)
set_target_properties(cine_encoder PROPERTIES
    OBJCXX_STANDARD 17
    OBJCXX_STANDARD_REQUIRED YES
)
target_compile_options(cine_encoder PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Werror=unguarded-availability>")
target_link_libraries(cine_encoder PRIVATE cine_media ${_macos_frameworks})

# MACOSX_BUNDLE uses the executable name for the bundle directory as
# well. Assemble the bundle explicitly to keep the two names independent.
function(cine_configure_app_bundle output_dir runtime_property)
    set(bundle_dir "${output_dir}/CineEncoder.app/Contents")
    set(MACOSX_BUNDLE_EXECUTABLE_NAME cine_encoder)
    set(MACOSX_BUNDLE_BUNDLE_NAME "Cine Encoder")
    set(MACOSX_BUNDLE_GUI_IDENTIFIER org.cineencoder.desktop)
    set(MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    configure_file(app/macos/Resources/Info.plist.in "${bundle_dir}/Info.plist")
    configure_file(app/macos/Resources/CineEncoder.icns "${bundle_dir}/Resources/CineEncoder.icns" COPYONLY)
    set_target_properties(cine_encoder PROPERTIES "${runtime_property}" "${bundle_dir}/MacOS")
endfunction()

if(CMAKE_CONFIGURATION_TYPES)
    foreach(config IN LISTS CMAKE_CONFIGURATION_TYPES)
        string(TOUPPER "${config}" config_upper)
        cine_configure_app_bundle("${CMAKE_CURRENT_BINARY_DIR}/${config}" "RUNTIME_OUTPUT_DIRECTORY_${config_upper}")
    endforeach()
    set(_cine_bundle_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/CineEncoder.app/Contents")
else()
    cine_configure_app_bundle("${CMAKE_CURRENT_BINARY_DIR}" RUNTIME_OUTPUT_DIRECTORY)
    set(_cine_bundle_dir "${CMAKE_CURRENT_BINARY_DIR}/CineEncoder.app/Contents")
endif()
install(TARGETS cine_encoder RUNTIME DESTINATION CineEncoder.app/Contents/MacOS)
install(FILES "${_cine_bundle_dir}/Info.plist" DESTINATION CineEncoder.app/Contents)
install(FILES "${_cine_bundle_dir}/Resources/CineEncoder.icns" DESTINATION CineEncoder.app/Contents/Resources)

option(CINE_MACOS_PACKAGE "Enable the standalone Cine Encoder macOS package targets" OFF)
if(CINE_MACOS_PACKAGE)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    add_executable(cine_macos_x265_probe EXCLUDE_FROM_ALL tools/macos-x265-probe.cpp)
    target_link_libraries(cine_macos_x265_probe PRIVATE cine_ffmpeg_libraries)
    foreach(target cine_encoder cine_macos_x265_probe)
        target_link_options(${target} PRIVATE "-Wl,-headerpad_max_install_names")
    endforeach()
    foreach(format IN ITEMS pkg dmg)
        add_custom_target(macos_${format}
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/package-macos.py"
                --app "${_cine_bundle_dir}/.."
                --probe "$<TARGET_FILE:cine_macos_x265_probe>"
                --output "${CMAKE_CURRENT_BINARY_DIR}/packages/$<CONFIG>/CineEncoder-${PROJECT_VERSION}.${format}"
            DEPENDS cine_encoder cine_macos_x265_probe
            USES_TERMINAL VERBATIM)
    endforeach()
endif()

if(BUILD_TESTING)
    # Compile the native test on every macOS test build, including CI.
    # Only register its execution when a desktop session is available.
    add_executable(macos_workspace_smoke MACOSX_BUNDLE app/macos/Tests/workspace_smoke.mm ${_macos_workspace_sources})
    set_target_properties(macos_workspace_smoke PROPERTIES
        OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.cineencoder.workspace-smoke")
    target_compile_options(macos_workspace_smoke PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Werror=unguarded-availability>")
    target_link_libraries(macos_workspace_smoke PRIVATE cine_media ${_macos_frameworks})
    option(CINE_MACOS_WORKSPACE_SMOKE "Run the AppKit workspace test in CTest (requires a logged-in WindowServer session)" OFF)
    if(CINE_MACOS_WORKSPACE_SMOKE)
        add_test(NAME macos_workspace_smoke COMMAND macos_workspace_smoke)
        set_tests_properties(macos_workspace_smoke PROPERTIES TIMEOUT 90)
    endif()
endif()
