# Applies this folder's patches to SDL's unpacked source (FetchContent's PATCH_COMMAND, run in that source).
# Each patch carries its marker: already there, nothing is done; an older revision of the Vulkan one there, the
# source must be unpacked again (delete the build's _deps/sdl3-src and -subbuild).
set(revision "KHDAYS_PIPELINE_CACHE_PATCH_2")
find_package(Git REQUIRED)
file(READ "src/gpu/vulkan/SDL_gpu_vulkan.c" vulkan_source)
string(FIND "${vulkan_source}" "${revision}" current)
string(FIND "${vulkan_source}" "KHDAYS_PIPELINE_CACHE_MAGIC" any)
if(NOT current EQUAL -1)
    # already applied
elseif(NOT any EQUAL -1)
    message(FATAL_ERROR "SDL: an older vulkan-pipeline-cache.patch is in this source; delete _deps/sdl3-src and _deps/sdl3-subbuild and configure again")
else()
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --ignore-whitespace -p1 "${CMAKE_CURRENT_LIST_DIR}/vulkan-pipeline-cache.patch"
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "SDL: vulkan-pipeline-cache.patch did not apply")
    endif()
endif()

# The GLES2 renderer's textures made outside SDL (the GLES backend's: glTexStorage2D, an immutable format the
# Mali's compute images need): SDL keeps their storage as it is (gles-external-texture.patch).
file(READ "src/render/opengles2/SDL_render_gles2.c" gles_source)
string(FIND "${gles_source}" "khdays GLES external texture" gles_done)
if(gles_done EQUAL -1)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --ignore-whitespace -p1 "${CMAKE_CURRENT_LIST_DIR}/gles-external-texture.patch"
        RESULT_VARIABLE gles_result)
    if(NOT gles_result EQUAL 0)
        message(FATAL_ERROR "SDL: gles-external-texture.patch did not apply")
    endif()
endif()
