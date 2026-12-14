add_executable(lr_4 main.cpp shadows.cpp ../third_party/lodepng.cpp)
set_target_properties(lr_4 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES)
if(APPLE)
    set_target_properties(lr_4 PROPERTIES MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "ru.nasy.cg.lab4"
        MACOSX_BUNDLE_BUNDLE_NAME "CG Lab 4")
endif()
target_link_libraries(lr_4 PRIVATE veekay Vulkan::Headers)
target_include_directories(lr_4 PRIVATE ../third_party)
target_compile_definitions(lr_4 PRIVATE LR4_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
    LR4_ASSET_DIR="${CMAKE_CURRENT_BINARY_DIR}/assets")
add_custom_target(lr_4_assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/../assets"
        "${CMAKE_CURRENT_BINARY_DIR}/assets")
if(MSVC)
    target_compile_definitions(lr_4 PRIVATE _USE_MATH_DEFINES)
endif()
find_program(LR4_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
set(LR4_SPIRV)
foreach(shader lighting.vert lighting.frag debug.vert debug.frag shadow.vert)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND ${LR4_GLSLC} --target-env=vulkan1.3 "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${output}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" VERBATIM)
    list(APPEND LR4_SPIRV "${output}")
endforeach()
add_custom_target(lr_4_shaders DEPENDS ${LR4_SPIRV})
add_dependencies(lr_4 lr_4_shaders lr_4_assets)
