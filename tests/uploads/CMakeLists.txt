# A focused executable using the production backend sources. No editor, window,
# engine context or scene is needed to measure synchronous resource uploads.
set(vk_root "${SAGE_ENGINE_ROOT}/engine/src/rhi/vulkan")
set(core_root "${SAGE_ENGINE_ROOT}/engine/src/sage/core")
find_package(Threads REQUIRED)
add_executable(sage_upload_benchmark main.cpp
    ${vk_root}/VulkanCommon.cpp ${vk_root}/VulkanDevice.cpp
    ${vk_root}/VulkanImage.cpp ${vk_root}/VulkanMemory.cpp
    ${vk_root}/VulkanResources.cpp ${vk_root}/VulkanPipeline.cpp
    ${vk_root}/VulkanShader.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/ResourceLedger.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/GraphicsDevice.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/null/NullDevice.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/opengl/OpenGLDevice.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/opengl/OpenGLResources.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/opengl/OpenGLCompute.cpp
    ${SAGE_ENGINE_ROOT}/engine/src/rhi/opengl/GLDebug.cpp
    ${core_root}/Log.cpp ${core_root}/Problems.cpp
    ${core_root}/CrashHandler.cpp ${core_root}/Paths.cpp)
target_sources(sage_upload_benchmark PRIVATE ${core_root}/Stats.cpp)
target_compile_features(sage_upload_benchmark PRIVATE cxx_std_17)
target_include_directories(sage_upload_benchmark PRIVATE "${SAGE_ENGINE_ROOT}/engine/src")
target_link_libraries(sage_upload_benchmark PRIVATE volk vma glm::glm glad Threads::Threads
    glslang glslang-default-resource-limits SPIRV ${CMAKE_DL_LIBS})
if (WIN32)
    target_compile_definitions(sage_upload_benchmark PRIVATE NOMINMAX)
    target_link_libraries(sage_upload_benchmark PRIVATE dbghelp)
endif()
add_test(NAME sage_upload_readback COMMAND sage_upload_benchmark --verify)
set_tests_properties(sage_upload_readback PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
