add_executable(lr_2 main.cpp)
set_target_properties(lr_2 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES)
target_link_libraries(lr_2 PRIVATE veekay Vulkan::Headers)
target_compile_definitions(lr_2 PRIVATE LR2_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders")
if(MSVC)
    target_compile_definitions(lr_2 PRIVATE _USE_MATH_DEFINES)
endif()
find_program(LR2_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
set(LR2_SPIRV)
foreach(shader lighting.vert lighting.frag debug.vert debug.frag)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND ${LR2_GLSLC} "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${output}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" VERBATIM)
    list(APPEND LR2_SPIRV "${output}")
endforeach()
add_custom_target(lr_2_shaders DEPENDS ${LR2_SPIRV})
add_dependencies(lr_2 lr_2_shaders)
