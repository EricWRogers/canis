set(CANIS_ENGINE_LIB CanisEngine)
option(CANIS_ENABLE_MCP "Build the opt-in local editor bridge" OFF)
if(CANIS_ENABLE_MCP AND (NOT CANIS_ENABLE_EDITOR OR CANIS_PLATFORM_WEB))
    message(FATAL_ERROR "CANIS_ENABLE_MCP requires the desktop editor")
endif()
option(CANIS_ENABLE_CSHARP "Enable C# asset scripting" OFF)

set(CANISENGINE_INCLUDE_DIRS "${PROJECT_SOURCE_DIR}/include")
message(STATUS "CANISENGINE_INCLUDE_DIRS ${CANISENGINE_INCLUDE_DIRS}")


file(GLOB_RECURSE CANIS_SOURCES CONFIGURE_DEPENDS src/*.c*)
file(GLOB_RECURSE CANIS_HEADERS CONFIGURE_DEPENDS include/Canis/*.h*)

list(APPEND CANIS_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ComponentPicker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/RectLayoutEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/RectLayoutSerialization.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Signal.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SignalEditor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/LOD.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/CombineMeshCollider.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Blockout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BlockoutEditing.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PostProcessPipeline.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Terrain.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TileMap2D.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/TileTerrainRules.cpp"
)

if(CANIS_ENABLE_EDITOR)
    list(APPEND CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorMeshEdit.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorStub.cpp")
else()
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorMeshEdit.cpp")
    # Inspector/tool translation units also reference the panel helper when the
    # editor runtime is disabled, so keep that small ImGui helper linked.
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/ShaderGraphEditor.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorRelease.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorScript.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorScriptTools.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/ScriptLanguageClient.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/ScriptSync.cpp")
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/CppSyntax.cpp")
endif()

set(CANIS_ENGINE_LIBRARY_TYPE SHARED)
if(CANIS_PLATFORM_WEB)
    set(CANIS_ENGINE_LIBRARY_TYPE STATIC)
endif()

if(NOT CANIS_ENABLE_CSHARP OR CANIS_PLATFORM_WEB)
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/Scripting/CSharpRuntime.cpp")
endif()
if(NOT CANIS_ENABLE_CSHARP OR NOT CANIS_PLATFORM_WEB)
    list(REMOVE_ITEM CANIS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/Scripting/CSharpWebRuntime.cpp")
endif()

add_library(${CANIS_ENGINE_LIB} ${CANIS_ENGINE_LIBRARY_TYPE} ${CANIS_HEADERS} ${CANIS_SOURCES})
if(WIN32 AND MSVC AND CANIS_ENGINE_LIBRARY_TYPE STREQUAL "SHARED")
    # Keep GameCode's automatic exports separate from the much larger engine DLL.
    set(_exports "${CMAKE_CURRENT_BINARY_DIR}/exports-$<CONFIG>")
    set(_filter "${CMAKE_CURRENT_SOURCE_DIR}/cmake/FilterExports.cmake")
    file(GENERATE OUTPUT "${_exports}.objs"
        CONTENT "$<JOIN:$<TARGET_OBJECTS:CanisEngine>,\n>\n")
    set_target_properties(CanisEngine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS OFF)
    set_property(TARGET CanisEngine APPEND PROPERTY LINK_DEPENDS "${_filter}")
    add_custom_command(TARGET CanisEngine PRE_LINK
        COMMAND "${CMAKE_COMMAND}" -E __create_def "${_exports}.raw.def" "${_exports}.objs"
        COMMAND "${CMAKE_COMMAND}" "-DBASE=${_exports}" -P "${_filter}"
        VERBATIM)
    target_link_options(CanisEngine PRIVATE "/DEF:${_exports}.def")
endif()

if(CANIS_ENABLE_EDITOR)
    # Keep the typeface and its license outside the game's asset index.
    add_custom_command(TARGET ${CANIS_ENGINE_LIB} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${CANIS_ENGINE_LIB}>/editor_resources"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fira-sans/FiraSans-Regular.ttf"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fira-sans/OFL.txt"
            "$<TARGET_FILE_DIR:${CANIS_ENGINE_LIB}>/editor_resources"
        VERBATIM)
endif()
if(CANIS_ENABLE_MCP)
    target_sources(${CANIS_ENGINE_LIB} PRIVATE tools/mcp/Bridge.cpp)
    if(BUILD_TESTING)
        set_property(SOURCE tools/mcp/Bridge.cpp APPEND PROPERTY COMPILE_DEFINITIONS CANIS_MCP_TESTING=1)
        add_executable(CanisMcpTransportFixture tests/McpTransportFixture.cpp)
        target_include_directories(CanisMcpTransportFixture PRIVATE include)
        target_link_libraries(CanisMcpTransportFixture PRIVATE glm)
        if(WIN32)
            target_link_libraries(CanisMcpTransportFixture PRIVATE advapi32)
        endif()
    endif()
    set_property(SOURCE src/App.cpp src/Editor.cpp tools/mcp/Bridge.cpp APPEND PROPERTY COMPILE_DEFINITIONS CANIS_MCP=1)
    if(WIN32)
        target_link_libraries(${CANIS_ENGINE_LIB} PRIVATE advapi32)
    endif()
endif()
include(cmake/SteamAudio.cmake)
if(CANIS_ENABLE_EDITOR)
    set_property(SOURCE src/Editor.cpp src/EditorScript.cpp src/EditorScriptTools.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS CANIS_GAME_BUILD_DIR="${CMAKE_BINARY_DIR}" CANIS_GAME_SOURCE_DIR="${PROJECT_SOURCE_DIR}/game")
endif()
set_target_properties(${CANIS_ENGINE_LIB} PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

target_include_directories(${CANIS_ENGINE_LIB}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    $<TARGET_PROPERTY:yaml-cpp,INTERFACE_INCLUDE_DIRECTORIES>
)
target_link_libraries(${CANIS_ENGINE_LIB}
    PUBLIC
    glm
    imgui
    SDL3::SDL3
    yaml-cpp
    PRIVATE
    SDL3_net::SDL3_net
    stb
    Jolt
)

target_compile_definitions(${CANIS_ENGINE_LIB}
    PUBLIC
    CANIS_EDITOR=${CANIS_EDITOR_DEFINE}
)

if(CANIS_ENABLE_EDITOR)
    target_link_libraries(${CANIS_ENGINE_LIB}
        PRIVATE
        imguizmo
    )
endif()

if(NOT CANIS_PLATFORM_WEB)
    target_link_libraries(${CANIS_ENGINE_LIB}
        PRIVATE
        libglew_static
    )
endif()

if(NOT TARGET Freetype::Freetype)
    message(FATAL_ERROR
        "CanisEngine requires the vendored FreeType submodule target. "
        "Run: git submodule update --init --recursive external/freetype")
endif()

target_link_libraries(${CANIS_ENGINE_LIB} PRIVATE Freetype::Freetype)
target_compile_definitions(${CANIS_ENGINE_LIB} PRIVATE CANIS_HAS_FREETYPE)

message(STATUS "CanisEngine: using vendored FreeType submodule")

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_test(NAME CanisWindowsExportPolicy
        COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/TestFilterExports.cmake")
    add_executable(CanisWeatherTransitionTests tests/WeatherTransitionTests.cpp)
    target_link_libraries(CanisWeatherTransitionTests PRIVATE CanisEngine)
    add_test(NAME CanisWeatherTransitionTests COMMAND CanisWeatherTransitionTests)
    add_executable(CanisDialogGraphTests tests/DialogGraphTests.cpp)
    target_link_libraries(CanisDialogGraphTests PRIVATE CanisEngine libglew_static Freetype::Freetype)
    add_test(NAME CanisDialogGraphTests COMMAND CanisDialogGraphTests)
    add_executable(CanisTextAssetTests tests/TextAssetTests.cpp)
    target_link_libraries(CanisTextAssetTests PRIVATE CanisEngine libglew_static Freetype::Freetype)
    add_test(NAME CanisTextAssetTests COMMAND CanisTextAssetTests "${CMAKE_SOURCE_DIR}/project")
    add_executable(CanisNavMeshSlopeTests tests/NavMeshSlopeTests.cpp)
    target_link_libraries(CanisNavMeshSlopeTests PRIVATE CanisEngine)
    add_test(NAME CanisNavMeshSlopeTests COMMAND CanisNavMeshSlopeTests)
    add_executable(CanisTweenTests tests/TweenTests.cpp)
    target_link_libraries(CanisTweenTests PRIVATE ${CANIS_ENGINE_LIB} SDL3::SDL3)
    add_test(NAME CanisTweenTests COMMAND CanisTweenTests)
    add_executable(CanisShaderGraphTests tests/ShaderGraphTests.cpp)
    add_executable(CanisRenderOptimizationTests tests/RenderOptimizationTests.cpp)
    target_link_libraries(CanisRenderOptimizationTests PRIVATE CanisEngine libglew_static yaml-cpp)
    add_test(NAME CanisRenderOptimizationTests COMMAND CanisRenderOptimizationTests "${CMAKE_SOURCE_DIR}/project")
    add_executable(CanisShapeKeyTests tests/ShapeKeyTests.cpp)
    target_link_libraries(CanisShapeKeyTests PRIVATE CanisEngine libglew_static)
    add_test(NAME CanisShapeKeyTests COMMAND CanisShapeKeyTests)
    add_executable(CanisVfxBeamTests tests/VfxBeamTests.cpp)
    target_link_libraries(CanisVfxBeamTests PRIVATE CanisEngine)
    add_test(NAME CanisVfxBeamTests COMMAND CanisVfxBeamTests)
    add_executable(CanisVfxProgramTests tests/VfxProgramTests.cpp)
    target_link_libraries(CanisVfxProgramTests PRIVATE CanisEngine libglew_static)
    add_test(NAME CanisVfxProgramTests COMMAND CanisVfxProgramTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trailing.vfxgraph"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/field.vfxgraph")
    add_executable(CanisSpriteAnimationTests tests/SpriteAnimationTests.cpp)
    target_link_libraries(CanisSpriteAnimationTests PRIVATE CanisEngine libglew_static SDL3::SDL3)
    add_test(NAME CanisSpriteAnimationTests COMMAND CanisSpriteAnimationTests
      "${CMAKE_SOURCE_DIR}/project/assets/defaults/textures/square.png")
    set_tests_properties(CanisSpriteAnimationTests PROPERTIES ENVIRONMENT "CANIS_EDITOR_RENDERER=opengl;SDL_AUDIO_DRIVER=dummy")
    add_executable(CombineModelTests tests/CombineModelTests.cpp)
    target_link_libraries(CombineModelTests PRIVATE CanisEngine libglew_static yaml-cpp SDL3::SDL3)
    find_program(CANIS_COMBINE_XVFB_RUN xvfb-run)
    if(CANIS_COMBINE_XVFB_RUN)
        add_test(NAME CombineModelTests COMMAND "${CANIS_COMBINE_XVFB_RUN}" -a $<TARGET_FILE:CombineModelTests> "${CMAKE_SOURCE_DIR}/project")
    else()
        add_test(NAME CombineModelTests COMMAND CombineModelTests "${CMAKE_SOURCE_DIR}/project")
    endif()
    add_executable(CanisDistanceFogTests tests/DistanceFogTests.cpp)
    target_link_libraries(CanisDistanceFogTests PRIVATE CanisEngine libglew_static)
    add_test(NAME CanisDistanceFogTests COMMAND CanisDistanceFogTests "${CMAKE_SOURCE_DIR}/project")
    add_executable(CanisBlendedHazeTests tests/BlendedHazeTests.cpp)
    target_link_libraries(CanisBlendedHazeTests PRIVATE CanisEngine libglew_static)
    add_test(NAME CanisBlendedHazeTests COMMAND CanisBlendedHazeTests "${CMAKE_SOURCE_DIR}/project"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trailing.vfxgraph")
    add_executable(CanisGpuPreferenceTests tests/GpuPreferenceTests.cpp)
    target_link_libraries(CanisGpuPreferenceTests PRIVATE CanisEngine)
    add_test(NAME CanisGpuPreferenceTests COMMAND CanisGpuPreferenceTests)
    add_executable(CanisProjectVersionTests tests/ProjectVersionTests.cpp)
    target_link_libraries(CanisProjectVersionTests PRIVATE CanisEngine)
    add_test(NAME CanisProjectVersionTests COMMAND CanisProjectVersionTests)
    target_link_libraries(CanisShaderGraphTests PRIVATE CanisEngine libglew_static yaml-cpp SDL3::SDL3)
    add_test(NAME CanisShaderGraphTests COMMAND CanisShaderGraphTests)
    add_executable(CanisTrailTests tests/TrailTests.cpp)
    target_link_libraries(CanisTrailTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisTrailTests COMMAND CanisTrailTests)
    add_executable(CanisAnimatorLayerTests tests/AnimatorLayerTests.cpp)
    target_link_libraries(CanisAnimatorLayerTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisAnimatorLayerTests COMMAND CanisAnimatorLayerTests)
    add_executable(CanisAnimatorRuntimeTests tests/AnimatorRuntimeTests.cpp)
    target_link_libraries(CanisAnimatorRuntimeTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisAnimatorRuntimeTests COMMAND CanisAnimatorRuntimeTests)
    set_tests_properties(CanisAnimatorRuntimeTests PROPERTIES TIMEOUT 30)
    add_executable(CanisAnimationTimelineTests tests/AnimationTimelineTests.cpp)
    target_link_libraries(CanisAnimationTimelineTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisAnimationTimelineTests COMMAND CanisAnimationTimelineTests)
    if(CANIS_ENABLE_EDITOR)
        add_executable(CanisEditorNavigationTests tests/EditorNavigationTests.cpp)
        target_link_libraries(CanisEditorNavigationTests PRIVATE ${CANIS_ENGINE_LIB})
        add_test(NAME CanisEditorNavigationTests COMMAND CanisEditorNavigationTests)
        add_executable(CanisEditorHistoryEventTests tests/EditorHistoryEventTests.cpp)
        target_link_libraries(CanisEditorHistoryEventTests PRIVATE imgui)
        add_test(NAME CanisEditorHistoryEventTests COMMAND CanisEditorHistoryEventTests)
        add_executable(CanisEditorPanelMaximizerTests tests/EditorPanelMaximizerTests.cpp src/EditorPanelMaximizer.cpp)
        target_include_directories(CanisEditorPanelMaximizerTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(CanisEditorPanelMaximizerTests PRIVATE imgui)
        add_test(NAME CanisEditorPanelMaximizerTests COMMAND CanisEditorPanelMaximizerTests)
        add_executable(CanisScriptEditingToolsTests tests/ScriptEditingToolsTests.cpp src/CppSyntax.cpp)
        target_include_directories(CanisScriptEditingToolsTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME CanisScriptEditingToolsTests COMMAND CanisScriptEditingToolsTests)
        find_program(CANIS_GDB gdb)
        find_program(CANIS_NETCOREDBG netcoredbg)
        find_program(CANIS_DEBUG_DOTNET dotnet)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND AND (CANIS_GDB OR CANIS_NETCOREDBG))
            add_executable(CanisScriptDebuggerTests tests/ScriptDebuggerTests.cpp)
            target_link_libraries(CanisScriptDebuggerTests PRIVATE ${CANIS_ENGINE_LIB})
            if(CANIS_GDB AND UNIX)
                execute_process(COMMAND "${CANIS_GDB}" -nx -batch -ex "python import gdb.dap"
                    RESULT_VARIABLE CANIS_HAS_GDB_DAP OUTPUT_QUIET ERROR_QUIET)
                if(CANIS_HAS_GDB_DAP EQUAL 0)
                    add_test(NAME CanisScriptNativeDebuggerTests COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/tests/ScriptDebuggerTests.py"
                        $<TARGET_FILE:CanisScriptDebuggerTests> native "${CMAKE_CXX_COMPILER}" "${CANIS_GDB}")
                endif()
            endif()
            if(CANIS_NETCOREDBG AND CANIS_DEBUG_DOTNET)
                add_test(NAME CanisScriptManagedDebuggerTests COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/ScriptDebuggerTests.py"
                    $<TARGET_FILE:CanisScriptDebuggerTests> managed "${CANIS_DEBUG_DOTNET}" "${CANIS_NETCOREDBG}")
            endif()
        endif()
        find_program(CANIS_CLANGD_EXECUTABLE clangd)
        if(CANIS_CLANGD_EXECUTABLE)
            add_executable(CanisScriptLanguageClientTests tests/ScriptLanguageClientTests.cpp)
            target_link_libraries(CanisScriptLanguageClientTests PRIVATE ${CANIS_ENGINE_LIB})
            add_test(NAME CanisScriptLanguageClientTests COMMAND CanisScriptLanguageClientTests)
        endif()
        add_executable(CanisReloadLibraryBackupTests tests/ReloadLibraryBackupTests.cpp)
        target_include_directories(CanisReloadLibraryBackupTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME CanisReloadLibraryBackupTests COMMAND CanisReloadLibraryBackupTests)
        add_executable(CanisCppSyntaxTests tests/CppSyntaxTests.cpp src/CppSyntax.cpp)
        target_include_directories(CanisCppSyntaxTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME CanisCppSyntaxTests COMMAND CanisCppSyntaxTests)
        add_executable(CanisScriptSyncTests tests/ScriptSyncTests.cpp src/ScriptSync.cpp)
        target_include_directories(CanisScriptSyncTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME CanisScriptSyncTests COMMAND CanisScriptSyncTests)
        add_executable(CanisScriptDocumentTests tests/ScriptDocumentTests.cpp)
        target_include_directories(CanisScriptDocumentTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
        add_test(NAME CanisScriptDocumentTests COMMAND CanisScriptDocumentTests)
        add_executable(CanisEditorGizmoTests tests/EditorGizmoTests.cpp)
        target_link_libraries(CanisEditorGizmoTests PRIVATE ${CANIS_ENGINE_LIB} imgui imguizmo)
        add_test(NAME CanisEditorGizmoTests COMMAND CanisEditorGizmoTests)
    endif()
    add_executable(CanisTransformTests tests/TransformTests.cpp)
    target_link_libraries(CanisTransformTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisTransformTests COMMAND CanisTransformTests)
    add_executable(CanisEditorTransformConstraintsTests tests/EditorTransformConstraintsTests.cpp)
    target_link_libraries(CanisEditorTransformConstraintsTests PRIVATE ${CANIS_ENGINE_LIB})
    add_test(NAME CanisEditorTransformConstraintsTests COMMAND CanisEditorTransformConstraintsTests)
    add_executable(CanisBlockoutGeometryTests
        tests/BlockoutGeometryTests.cpp
    )
    target_link_libraries(CanisBlockoutGeometryTests PRIVATE ${CANIS_ENGINE_LIB})
    set_target_properties(CanisBlockoutGeometryTests PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
    )
    add_test(NAME CanisBlockoutGeometryTests COMMAND CanisBlockoutGeometryTests)
endif()

add_executable(${PROJECT_NAME} main.cpp)

target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(${PROJECT_NAME}
    PUBLIC
    glm
    imgui
    ${CANIS_ENGINE_LIB}
    PRIVATE
    SDL3::SDL3
    stb
)

target_compile_definitions(${PROJECT_NAME}
    PRIVATE
    CANIS_EDITOR=${CANIS_EDITOR_DEFINE}
)

if(CANIS_ENABLE_EDITOR AND NOT CANIS_PLATFORM_WEB AND NOT ANDROID)
    add_executable(CanisPlayDebugger tools/PlayDebugger.cpp)
    target_include_directories(CanisPlayDebugger PRIVATE include src)
    target_link_libraries(CanisPlayDebugger PRIVATE SDL3::SDL3 imgui libglew_static)
    add_dependencies(${PROJECT_NAME} CanisPlayDebugger)
endif()

if(CANIS_ENABLE_EDITOR)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        imguizmo
    )
endif()

if(NOT CANIS_PLATFORM_WEB)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        libglew_static
    )
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)

if(CANIS_PLATFORM_WEB)
    set(CANIS_WEB_STACK_SIZE "5242880" CACHE STRING "Stack size in bytes for web exports")
    set_target_properties(${PROJECT_NAME} PROPERTIES
        OUTPUT_NAME index
        SUFFIX ".html"
        RUNTIME_OUTPUT_DIRECTORY "${CANIS_WEB_EXPORT_DIRECTORY}"
    )

    target_link_options(${PROJECT_NAME}
        PRIVATE
        "SHELL:-sALLOW_MEMORY_GROWTH=1"
        "SHELL:-sDECLARE_ASM_MODULE_EXPORTS=0"
        "SHELL:-sFORCE_FILESYSTEM=1"
        "SHELL:-lidbfs.js"
        "SHELL:-sNO_EXIT_RUNTIME=1"
        "SHELL:-sSTACK_SIZE=${CANIS_WEB_STACK_SIZE}"
        "SHELL:-sMIN_WEBGL_VERSION=2"
        "SHELL:-sMAX_WEBGL_VERSION=2"
        "SHELL:--shell-file ${CMAKE_SOURCE_DIR}/project/web/shell.html"
        "SHELL:--pre-js ${CMAKE_SOURCE_DIR}/project/web/persistence.js"
        "SHELL:--preload-file \"${CANIS_BUILD_ASSETS_DIRECTORY}@/assets\""
    )
    if(CANIS_BUILD_SETTINGS_DIRECTORY)
        target_link_options(${PROJECT_NAME} PRIVATE
            "SHELL:--preload-file \"${CANIS_BUILD_SETTINGS_DIRECTORY}@/project_settings\"")
        file(GLOB_RECURSE CANIS_WEB_SETTINGS CONFIGURE_DEPENDS "${CANIS_BUILD_SETTINGS_DIRECTORY}/*")
        set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS ${CANIS_WEB_SETTINGS})
    else()
        target_link_options(${PROJECT_NAME} PRIVATE
            "SHELL:--preload-file \"${CANIS_PROJECT_CONFIG}@/project_settings/project.canis\"")
    endif()
    file(GLOB_RECURSE CANIS_WEB_ASSETS CONFIGURE_DEPENDS "${CANIS_BUILD_ASSETS_DIRECTORY}/*")
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
        ${CANIS_WEB_ASSETS} "${CANIS_PROJECT_CONFIG}")
endif()

target_precompile_headers(${PROJECT_NAME}
    PUBLIC
    <string>
    <vector>
)

#add_custom_command(TARGET CanisEngine POST_BUILD
#    COMMAND ${CMAKE_COMMAND} -E copy_if_different
#        $<TARGET_FILE:${PROJECT_NAME}>
#        $<TARGET_FILE_DIR:CanisEngine>
#)

# SDL enum constants are not preprocessor macros. Feature-detect the vendored
# header so old pinned SDL revisions and future Steam-family revisions both build.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/external/SDL/include/SDL3/SDL_gamepad.h")
file(READ "${CMAKE_SOURCE_DIR}/external/SDL/include/SDL3/SDL_gamepad.h" CANIS_SDL_GAMEPAD_HEADER)
if(CANIS_SDL_GAMEPAD_HEADER MATCHES "SDL_GAMEPAD_TYPE_STEAM")
    target_compile_definitions(CanisEngine PRIVATE CANIS_SDL_HAS_STEAM_GAMEPAD_TYPE=1)
else()
    target_compile_definitions(CanisEngine PRIVATE CANIS_SDL_HAS_STEAM_GAMEPAD_TYPE=0)
endif()
if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisInputFocusTests tests/InputFocusTests.cpp)
    target_link_libraries(CanisInputFocusTests PRIVATE CanisEngine)
    add_test(NAME CanisInputFocusTests COMMAND CanisInputFocusTests)
    add_executable(CanisInputActionsTests tests/InputActionsTests.cpp)
    target_link_libraries(CanisInputActionsTests PRIVATE CanisEngine)
    add_test(NAME CanisInputActionsTests COMMAND CanisInputActionsTests)
endif()

include(cmake/SteamInput.cmake)

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisInputRebindingTests tests/InputRebindingTests.cpp)
    target_link_libraries(CanisInputRebindingTests PRIVATE CanisEngine)
    add_test(NAME CanisInputRebindingTests COMMAND CanisInputRebindingTests)
endif()

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisSpatialAudioTests tests/SpatialAudioTests.cpp)
    target_link_libraries(CanisSpatialAudioTests PRIVATE CanisEngine)
    add_test(NAME CanisSpatialAudioTests COMMAND CanisSpatialAudioTests)
    add_executable(CanisRectLayoutTests tests/RectLayoutTests.cpp)
    target_link_libraries(CanisRectLayoutTests PRIVATE CanisEngine)
    add_test(NAME CanisRectLayoutTests COMMAND CanisRectLayoutTests)
    add_executable(CanisRectAnchorTests tests/RectAnchorTests.cpp)
    target_link_libraries(CanisRectAnchorTests PRIVATE CanisEngine libglew_static stb)
    add_test(NAME CanisRectAnchorTests COMMAND CanisRectAnchorTests)
    add_executable(CanisComponentLifecycleTests tests/ComponentLifecycleTests.cpp)
    target_link_libraries(CanisComponentLifecycleTests PRIVATE CanisEngine)
    add_test(NAME CanisComponentLifecycleTests COMMAND CanisComponentLifecycleTests)
    add_executable(CanisComponentPickerTests tests/ComponentPickerTests.cpp)
    target_link_libraries(CanisComponentPickerTests PRIVATE CanisEngine)
    add_test(NAME CanisComponentPickerTests COMMAND CanisComponentPickerTests)
    if(CANIS_ENABLE_EDITOR)
        add_executable(CanisComponentClipboardTests tests/ComponentClipboardTests.cpp)
        target_link_libraries(CanisComponentClipboardTests PRIVATE CanisEngine imgui imguizmo)
        add_test(NAME CanisComponentClipboardTests COMMAND CanisComponentClipboardTests "${CMAKE_SOURCE_DIR}/project")
    endif()
    add_executable(CanisNativeBindingsTests tests/NativeBindingsTests.cpp)
    target_link_libraries(CanisNativeBindingsTests PRIVATE CanisEngine)
    add_test(NAME CanisNativeBindingsTests COMMAND CanisNativeBindingsTests)
    add_executable(CanisEntityLifetimeTests tests/EntityLifetimeTests.cpp)
    target_link_libraries(CanisEntityLifetimeTests PRIVATE CanisEngine)
    add_test(NAME CanisEntityLifetimeTests COMMAND CanisEntityLifetimeTests)
    add_executable(CanisSignalTests tests/SignalTests.cpp)
    target_link_libraries(CanisSignalTests PRIVATE CanisEngine)
    add_test(NAME CanisSignalTests COMMAND CanisSignalTests)
    add_executable(CanisConfigHelperTests tests/ConfigHelperTests.cpp)
    target_link_libraries(CanisConfigHelperTests PRIVATE CanisEngine)
    add_test(NAME CanisConfigHelperTests COMMAND CanisConfigHelperTests)
    add_executable(CanisAssetWatchTests tests/AssetWatchTests.cpp)
    target_link_libraries(CanisAssetWatchTests PRIVATE CanisEngine)
    add_test(NAME CanisAssetWatchTests COMMAND CanisAssetWatchTests)
    add_executable(CanisRigidbodyRotationTests tests/RigidbodyRotationTests.cpp)
    target_link_libraries(CanisRigidbodyRotationTests PRIVATE CanisEngine)
    add_test(NAME CanisRigidbodyRotationTests COMMAND CanisRigidbodyRotationTests)
    add_executable(CanisPhysics2DTests tests/Physics2DTests.cpp)
    target_link_libraries(CanisPhysics2DTests PRIVATE CanisEngine)
    add_test(NAME CanisPhysics2DTests COMMAND CanisPhysics2DTests)

    add_executable(CanisTileTerrainTests tests/TileTerrainTests.cpp)
    target_link_libraries(CanisTileTerrainTests PRIVATE CanisEngine)
    add_test(NAME CanisTileTerrainTests COMMAND CanisTileTerrainTests)
    add_executable(CanisLODTests tests/LODTests.cpp)
    target_link_libraries(CanisLODTests PRIVATE CanisEngine)
    add_test(NAME CanisLODTests COMMAND CanisLODTests)
    add_executable(CanisProfilerTests tests/ProfilerTests.cpp)
    target_link_libraries(CanisProfilerTests PRIVATE CanisEngine)
    add_test(NAME CanisProfilerTests COMMAND CanisProfilerTests)
endif()

include(cmake/OpenXR.cmake)

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB AND (CANIS_XVFB_RUN OR CANIS_ENABLE_MCP))
    set(_canis_editor_test_runner)
    if(CANIS_XVFB_RUN)
        set(_canis_editor_test_runner "${CANIS_XVFB_RUN}" -a)
    endif()
    add_executable(CanisAssetBrowserTests tests/AssetBrowserTests.cpp)
    target_compile_features(CanisAssetBrowserTests PRIVATE cxx_std_20)
    add_test(NAME CanisAssetBrowserTests COMMAND CanisAssetBrowserTests)
    if(CANIS_ENABLE_EDITOR)
        add_executable(CanisSceneTabsTests tests/SceneTabsTests.cpp)
        if(CANIS_ENABLE_MCP)
            target_compile_definitions(CanisSceneTabsTests PRIVATE CANIS_MCP_TESTING=1)
        endif()
        target_link_libraries(CanisSceneTabsTests PRIVATE CanisEngine imgui imguizmo libglew_static stb)
        add_test(NAME CanisBatchHistoryTests COMMAND ${_canis_editor_test_runner} $<TARGET_FILE:CanisSceneTabsTests>
            "${PROJECT_SOURCE_DIR}/project/assets/shaders" --batch-only)
        add_test(NAME CanisPrefabFramingTests COMMAND ${_canis_editor_test_runner} $<TARGET_FILE:CanisSceneTabsTests>
            "${PROJECT_SOURCE_DIR}/project/assets/shaders" --framing-only)
        add_test(NAME CanisSceneTabsTests COMMAND ${_canis_editor_test_runner} $<TARGET_FILE:CanisSceneTabsTests>
            "${PROJECT_SOURCE_DIR}/project/assets/shaders")
    endif()
endif()

target_compile_definitions(${CANIS_ENGINE_LIB} PUBLIC CANIS_CSHARP=$<BOOL:${CANIS_ENABLE_CSHARP}>)
if(CANIS_ENABLE_CSHARP)
    include(cmake/CSharp.cmake)
endif()

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB AND CANIS_XVFB_RUN)
    add_executable(CanisUIButtonNavigationTests tests/UIButtonNavigationTests.cpp)
    target_link_libraries(CanisUIButtonNavigationTests PRIVATE CanisEngine)
    add_test(NAME CanisUIButtonNavigationTests COMMAND "${CANIS_XVFB_RUN}" -a $<TARGET_FILE:CanisUIButtonNavigationTests>)
endif()

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisPlayerPrefsTests tests/PlayerPrefsTests.cpp)
    target_link_libraries(CanisPlayerPrefsTests PRIVATE CanisEngine)
    add_test(NAME CanisPlayerPrefsTests COMMAND CanisPlayerPrefsTests)
endif()

# Native FBX/Unity import. Vendored ufbx is pinned and requires no interpreter.
add_library(CanisFBX STATIC vendor/ufbx/ufbx.c)
set_target_properties(CanisFBX PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(CanisEngine PRIVATE CanisFBX)
find_package(TIFF QUIET)
if(TIFF_FOUND)
    target_link_libraries(CanisEngine PRIVATE TIFF::TIFF)
    target_compile_definitions(CanisEngine PRIVATE CANIS_HAS_TIFF=1)
endif()
if(NOT CANIS_PLATFORM_WEB)
    add_executable(canis-asset-tool tools/AssetTool.cpp)
    target_link_libraries(canis-asset-tool PRIVATE CanisEngine)
endif()

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisNativeBakeTests tests/NativeBakeTests.cpp)
    target_link_libraries(CanisNativeBakeTests PRIVATE CanisEngine)
    target_include_directories(CanisNativeBakeTests PRIVATE "${CMAKE_SOURCE_DIR}/external/stb/stb")
    target_compile_definitions(CanisNativeBakeTests PRIVATE CANIS_BAKE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/unity")
    add_test(NAME CanisNativeBakeTests COMMAND CanisNativeBakeTests)
    add_executable(CanisProceduralSkyTests tests/ProceduralSkyTests.cpp)
    target_link_libraries(CanisProceduralSkyTests PRIVATE CanisEngine yaml-cpp stb)
    target_include_directories(CanisProceduralSkyTests PRIVATE "${CMAKE_SOURCE_DIR}/external/stb/stb")
    add_test(NAME CanisProceduralSkyTests COMMAND CanisProceduralSkyTests)
endif()

# Texture import settings and sprite regions are shared by editor and runtime.
if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisTextureImportTests tests/TextureImportTests.cpp)
    target_link_libraries(CanisTextureImportTests PRIVATE CanisEngine libglew_static yaml-cpp stb SDL3::SDL3)
    add_executable(CanisSpriteSheetTests tests/SpriteSheetTests.cpp)
    target_link_libraries(CanisSpriteSheetTests PRIVATE CanisEngine yaml-cpp)
    add_test(NAME CanisSpriteSheetTests COMMAND CanisSpriteSheetTests)
    find_program(CANIS_TEXTURE_XVFB_RUN xvfb-run)
    if(CANIS_TEXTURE_XVFB_RUN)
        add_test(NAME CanisTextureImportTests COMMAND "${CANIS_TEXTURE_XVFB_RUN}" -a $<TARGET_FILE:CanisTextureImportTests>)
    else()
        add_test(NAME CanisTextureImportTests COMMAND CanisTextureImportTests)
    endif()
    if(CANIS_ENABLE_EDITOR)
        add_executable(CanisTextureInspectorTests tests/TextureInspectorTests.cpp)
        target_link_libraries(CanisTextureInspectorTests PRIVATE CanisEngine imgui imguizmo libglew_static yaml-cpp stb SDL3::SDL3)
        if(CANIS_TEXTURE_XVFB_RUN)
            add_test(NAME CanisTextureInspectorTests COMMAND "${CANIS_TEXTURE_XVFB_RUN}" -a $<TARGET_FILE:CanisTextureInspectorTests>)
        else()
            add_test(NAME CanisTextureInspectorTests COMMAND CanisTextureInspectorTests)
        endif()
    endif()
endif()

# Header-driven editor metadata uses a small host tool, with no runtime dependencies.
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(CanisScriptExports tools/ScriptExports.cpp src/ScriptSync.cpp)
    target_include_directories(CanisScriptExports PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    set_target_properties(CanisScriptExports PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/EditorExports.cmake")

if(BUILD_TESTING AND TARGET CanisScriptExports)
    add_executable(CanisEditorExportTests tests/EditorExportTests.cpp tests/EditorExportTests.hpp)
    target_link_libraries(CanisEditorExportTests PRIVATE CanisEngine)
    canis_generate_editor_exports(CanisEditorExportTests "${CMAKE_CURRENT_SOURCE_DIR}/tests" "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    add_test(NAME CanisEditorExportTests COMMAND CanisEditorExportTests)
endif()

if(BUILD_TESTING AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisTerrainChunkTests tests/TerrainChunkTests.cpp)
    target_link_libraries(CanisTerrainChunkTests PRIVATE CanisEngine libglew_static)
    add_test(NAME CanisTerrainChunkTests COMMAND CanisTerrainChunkTests)
    add_executable(CanisWaterSurfaceTests tests/WaterSurfaceTests.cpp)
    target_link_libraries(CanisWaterSurfaceTests PRIVATE CanisEngine)
    add_test(NAME CanisWaterSurfaceTests COMMAND CanisWaterSurfaceTests)
endif()

option(CANIS_WEBGPU_EXPORT "Build the native WebGPU blockout scene exporter" OFF)
if(CANIS_WEBGPU_EXPORT AND NOT CANIS_PLATFORM_WEB)
    add_executable(CanisWebGPUExport tools/webgpu/Export.cpp)
    target_link_libraries(CanisWebGPUExport PRIVATE CanisEngine yaml-cpp stb libglew_static)
endif()

include(cmake/WebGPU.cmake)
if(CANIS_WEBGPU_PREVIEW)
    include(cmake/WebGPUXR.cmake)
    add_subdirectory(tools/webgpu EXCLUDE_FROM_ALL)
    target_sources(CanisEngine PRIVATE src/VR/WebGPUXR.cpp)
    set_property(SOURCE src/VR/VRSystem.cpp APPEND PROPERTY COMPILE_DEFINITIONS CANIS_WEBGPU_PREVIEW=1)
    if(CANIS_XR_VULKAN)
        add_dependencies(CanisWebGPURenderer CanisXRNative)
    endif()
    # CTest registers the blend test even without external benchmark captures.
    if(BUILD_TESTING)
        add_custom_target(CanisWebGPUBlendTestBuild ALL DEPENDS CanisWebGPUParticles)
    endif()
    set_target_properties(CanisWebGPURenderer PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_sources(CanisEngine PRIVATE tools/webgpu/Preview.cpp)
    target_sources(CanisEngine PRIVATE tools/webgpu/EditorGPU.cpp tools/webgpu/EditorViewport.cpp tools/webgpu/EffectProgram.cpp)
    if(CANIS_ENABLE_EDITOR)
        add_executable(CanisWebGPUStudioTests EXCLUDE_FROM_ALL tests/WebGPUStudioTests.cpp)
        target_link_libraries(CanisWebGPUStudioTests PRIVATE CanisEngine)
    endif()
    set_property(SOURCE tools/webgpu/EditorViewport.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/tools/webgpu")
    set_property(SOURCE src/Editor.cpp src/EditorGraphics.cpp src/IOManager.cpp src/Asset.cpp src/ShaderGraph.cpp src/ShaderGraphEditor.cpp src/ECS/Systems/LightingProbes.cpp APPEND PROPERTY COMPILE_DEFINITIONS CANIS_WEBGPU_PREVIEW=1)
    set_property(SOURCE src/VfxGraphEditor.cpp src/ECS/Systems/MeshRenderer3DSystem.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        CANIS_WEBGPU_PREVIEW=1 CANIS_PARTICLE_SHADER=nullptr)
    set_property(SOURCE src/App.cpp src/ECS/Systems/SpriteRenderer2DSystem.cpp
        src/ECS/Systems/MeshRenderer3DSystem.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS CANIS_WEBGPU_PREVIEW=1)
    target_link_libraries(CanisEngine PRIVATE CanisWebGPURenderer)
    if(WIN32 AND CANIS_XR_VULKAN)
        set(_wgpu_runtime "${xr_lib}/wgpu_native.dll")
    elseif(WIN32)
        set(_wgpu_runtime "${WGPU_ROOT}/lib/wgpu_native.dll")
    else()
        set(_wgpu_runtime "${WGPU_LIBRARY}")
    endif()
    add_custom_command(TARGET CanisEngine POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_wgpu_runtime}" "$<TARGET_FILE_DIR:CanisEngine>")
endif()
