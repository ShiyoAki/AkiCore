cmake_minimum_required(VERSION 3.24)
project(BedrockCore VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(CORE_BUILD_EXAMPLES "Build examples/item_demo" ON)
option(CORE_BUILD_TESTS "Build core_tests and core_sigcheck" ON)
option(CORE_WITH_LEVILAMINA "Windows: map the lifecycle onto LeviLamina (phase 2, unverified)" OFF)

set(CORE_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
foreach(dep fmt/include nlohmann_json/include preloader/include)
    if(NOT EXISTS "${CORE_THIRD_PARTY}/${dep}")
        message(FATAL_ERROR "Missing third_party/${dep}. Run scripts/fetch_deps.ps1 first.")
    endif()
endforeach()

include(cmake/EmbedSignatures.cmake)

set(CORE_COMMON_SOURCES
    src/common/Config.cpp
    src/common/EventBus.cpp
    src/common/Hook.cpp
    src/common/Items.cpp
    src/common/Log.cpp
    src/common/Network.cpp
    src/common/Paths.cpp
    src/common/Pattern.cpp
    src/common/Platform.cpp
    src/common/Runtime.cpp
    src/common/SignatureTable.cpp
)

# Header-only dependencies shared by every target.
add_library(core_deps INTERFACE)
target_include_directories(core_deps SYSTEM INTERFACE
    "${CORE_THIRD_PARTY}/fmt/include"
    "${CORE_THIRD_PARTY}/nlohmann_json/include"
)
target_compile_definitions(core_deps INTERFACE FMT_HEADER_ONLY=1)

# core_add_library(<name> <ANDROID|WINDOWS> <backend sources...>)
function(core_add_library name platform)
    string(TOLOWER "${platform}" platform_lower)
    if(platform STREQUAL "ANDROID")
        set(sig "${CMAKE_CURRENT_SOURCE_DIR}/data/signatures/android-arm64.json")
    else()
        set(sig "${CMAKE_CURRENT_SOURCE_DIR}/data/signatures/windows-x64.json")
    endif()
    core_embed_signatures(embedded "${sig}")
    add_library(${name} STATIC ${CORE_COMMON_SOURCES} ${ARGN} "${embedded}")
    target_include_directories(${name}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(${name} PUBLIC CORE_PLATFORM_${platform}=1)
    target_link_libraries(${name} PUBLIC core_deps)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /utf-8 /EHsc)
    else()
        # Hidden visibility: several mods each link their own copy of Core into
        # a process where Preloader loads them RTLD_GLOBAL; nothing but the
        # entry point may be exported or the copies would interpose.
        target_compile_options(${name} PUBLIC -fvisibility=hidden -fvisibility-inlines-hidden
                                       PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endfunction()

if(ANDROID)
    core_add_library(bedrock_core ANDROID
        src/platform/android/AndroidBackend.cpp
        src/platform/android/AndroidGame.cpp
        src/platform/android/AndroidVersion.cpp
        src/platform/android/Entry.cpp
    )
    target_include_directories(bedrock_core SYSTEM PUBLIC "${CORE_THIRD_PARTY}/preloader/include")
    target_link_libraries(bedrock_core PUBLIC log dl)
endif()

if(WIN32 OR NOT ANDROID)
    set(core_windows_name bedrock_core)
else()
    # On Android the stub backend is still built: core_tests run against it on
    # the device, which also proves the Windows headers compile unchanged.
    set(core_windows_name bedrock_core_stub)
endif()
core_add_library(${core_windows_name} WINDOWS
    src/platform/windows/WindowsBackend.cpp
    src/platform/windows/Entry.cpp
)
if(CORE_WITH_LEVILAMINA)
    target_compile_definitions(${core_windows_name} PUBLIC CORE_WITH_LEVILAMINA=1)
endif()

# core_add_mod(<target>
#     ID <folder name>  NAME <display name>  VERSION <x.y.z>  AUTHOR <name>
#     SOURCES <...>  [RESOURCES <dir>]  [MINECRAFT_VERSIONS <...>])
# Builds lib<target>.so and stages <build>/mods/<ID>/ with manifest.json, the
# library and resources/, plus <build>/mods/<ID>.zip of that folder.
function(core_add_mod target)
    cmake_parse_arguments(MOD "" "ID;NAME;VERSION;AUTHOR;RESOURCES" "SOURCES;MINECRAFT_VERSIONS" ${ARGN})
    add_library(${target} SHARED ${MOD_SOURCES})
    target_link_libraries(${target} PRIVATE bedrock_core)
    if(ANDROID)
        target_link_options(${target} PRIVATE
            # Keep the static libc++ private; Core itself is already hidden by
            # -fvisibility=hidden and only PLGetModRegistration is exported.
            -Wl,--exclude-libs,libc++_static.a -Wl,--exclude-libs,libc++abi.a -Wl,--exclude-libs,libunwind.a
            -Wl,--gc-sections -Wl,-z,defs -Wl,--build-id=sha1)
        set(stage "${CMAKE_BINARY_DIR}/mods/${MOD_ID}")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/mods")
        set(versions "")
        foreach(v IN LISTS MOD_MINECRAFT_VERSIONS)
            string(APPEND versions "\"${v}\", ")
        endforeach()
        string(REGEX REPLACE ", $" "" versions "${versions}")
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${target}.manifest.json" CONTENT
"{
  \"type\": \"preload-native\",
  \"name\": \"${MOD_NAME}\",
  \"author\": \"${MOD_AUTHOR}\",
  \"version\": \"${MOD_VERSION}\",
  \"entry\": \"lib${target}.so\",
  \"minecraft_versions\": [${versions}],
  \"icon\": \"\"
}
")
        set(copy_resources "")
        set(resource_files "")
        if(MOD_RESOURCES)
            set(copy_resources COMMAND ${CMAKE_COMMAND} -E copy_directory "${MOD_RESOURCES}" "${stage}/resources")
            file(GLOB_RECURSE resource_files CONFIGURE_DEPENDS "${MOD_RESOURCES}/*")
        endif()
        set(manifest "${CMAKE_CURRENT_BINARY_DIR}/${target}.manifest.json")
        set(archive "${CMAKE_BINARY_DIR}/mods/${MOD_ID}.zip")
        # Re-staged whenever the library, the manifest or a resource changes.
        add_custom_command(OUTPUT "${archive}"
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${stage}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${stage}"
            COMMAND ${CMAKE_COMMAND} -E copy "${manifest}" "${stage}/manifest.json"
            COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${target}>" "${stage}/"
            COMMAND "${CMAKE_STRIP}" --strip-unneeded "${stage}/$<TARGET_FILE_NAME:${target}>"
            ${copy_resources}
            COMMAND ${CMAKE_COMMAND} -E tar cf "${archive}" --format=zip "${MOD_ID}"
            WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/mods"
            DEPENDS ${target} "${manifest}" ${resource_files}
            COMMENT "Staging mod ${MOD_ID}"
            VERBATIM)
        add_custom_target(${target}_stage ALL DEPENDS "${archive}")
    endif()
endfunction()

if(CORE_BUILD_EXAMPLES AND ANDROID)
    add_subdirectory(examples/item_demo)
endif()

if(CORE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
