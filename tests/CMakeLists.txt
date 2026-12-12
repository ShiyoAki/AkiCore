# core_tests: portable logic (event bus, config, patterns, signature table,
# lifecycle) against the stub backend. On Android it is an arm64 executable to
# run from /data/local/tmp; elsewhere it runs on the host.
if(ANDROID)
    set(core_test_lib bedrock_core_stub)
else()
    set(core_test_lib bedrock_core)
endif()

add_executable(core_tests core_tests.cpp)
target_link_libraries(core_tests PRIVATE ${core_test_lib})
target_include_directories(core_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")

# core_sigcheck <libminecraftpe.so>: scans a game library *file* with the
# embedded signature table and reports, per target, which strategy resolves.
if(ANDROID)
    core_embed_signatures(sigcheck_embedded "${PROJECT_SOURCE_DIR}/data/signatures/android-arm64.json")
    add_executable(core_sigcheck sigcheck.cpp
        "${PROJECT_SOURCE_DIR}/src/common/Pattern.cpp"
        "${PROJECT_SOURCE_DIR}/src/common/SignatureTable.cpp"
        "${sigcheck_embedded}")
    target_include_directories(core_sigcheck PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/include")
    target_link_libraries(core_sigcheck PRIVATE core_deps)
endif()
