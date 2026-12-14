add_executable(lr_3 main.cpp ../third_party/lodepng.cpp)
set_target_properties(lr_3 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES)
if(APPLE)
    set_target_properties(lr_3 PROPERTIES MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "ru.nasy.cg.lab3"
        MACOSX_BUNDLE_BUNDLE_NAME "CG Lab 3")
endif()
target_link_libraries(lr_3 PRIVATE veekay Vulkan::Headers)
target_include_directories(lr_3 PRIVATE ../third_party)
target_compile_definitions(lr_3 PRIVATE LR3_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
    LR3_ASSET_DIR="${CMAKE_CURRENT_BINARY_DIR}/assets")
add_custom_target(lr_3_assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/../assets"
        "${CMAKE_CURRENT_BINARY_DIR}/assets")
if(MSVC)
    target_compile_definitions(lr_3 PRIVATE _USE_MATH_DEFINES)
endif()
find_program(LR3_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
set(LR3_SPIRV)
foreach(shader lighting.vert lighting.frag debug.vert debug.frag)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND ${LR3_GLSLC} "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" -o "${output}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${shader}" VERBATIM)
    list(APPEND LR3_SPIRV "${output}")
endforeach()
add_custom_target(lr_3_shaders DEPENDS ${LR3_SPIRV})
add_dependencies(lr_3 lr_3_shaders lr_3_assets)
