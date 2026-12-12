# core_embed_signatures(<out_var> <json_file>)
# Generates a .cpp that defines core::detail::embeddedSignatures() returning
# the JSON text, and stores its path in <out_var>. Editing the JSON re-runs
# the configure step.
function(core_embed_signatures out_var json_file)
    get_filename_component(name "${json_file}" NAME_WE)
    string(MAKE_C_IDENTIFIER "${name}" id)
    set(out "${CMAKE_BINARY_DIR}/generated/EmbeddedSignatures_${id}.cpp")
    file(READ "${json_file}" CORE_SIGNATURE_JSON)
    if(CORE_SIGNATURE_JSON MATCHES "\\)CORE_SIG\"")
        message(FATAL_ERROR "${json_file} contains the raw-string delimiter )CORE_SIG\"")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${json_file}")
    set(content "// Generated from ${json_file}. Do not edit.\n#include <string_view>\n\nnamespace core::detail {\nstd::string_view embeddedSignatures() noexcept {\n    static constexpr char kJson[] = R\"CORE_SIG(${CORE_SIGNATURE_JSON})CORE_SIG\";\n    return {kJson, sizeof(kJson) - 1};\n}\n}  // namespace core::detail\n")
    file(CONFIGURE OUTPUT "${out}" CONTENT "${content}" @ONLY)
    set(${out_var} "${out}" PARENT_SCOPE)
endfunction()
