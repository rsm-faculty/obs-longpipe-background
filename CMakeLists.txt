cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(compilerconfig)
include(defaults)
include(helpers)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/deps")
include(onnxruntime)
include(models)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

# Update check (Windows): asks through OBS's window, downloads with WinHTTP.
find_package(obs-frontend-api REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
if(WIN32)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE winhttp shell32)
endif()

# ONNX Runtime is loaded at run time from the plugin's own folder (never linked),
# so an older onnxruntime.dll that ships with Windows can't be picked up by mistake.
target_include_directories(${CMAKE_PROJECT_NAME} SYSTEM PRIVATE "${ORT_INCLUDE_DIR}")
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE NOMINMAX ORT_API_MANUAL_INIT ORT_VERSION_STR="${ORT_VERSION}")
if(UNIX)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE src/plugin-main.c src/cutout-filter.cpp src/matting.cpp src/ort-loader.cpp src/updater.cpp
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

if(WIN32)
  # OBS 33+ loads plugins from ProgramData/obs-studio/plugins/<name>/<name>.dll and marks the
  # older <name>/bin/64bit/<name>.dll layout as Legacy. Ship both: OBS 33+ picks the new one
  # (and skips the duplicate), OBS 30 to 32 use bin/64bit. Runtime DLLs stay in bin/64bit.
  install(FILES "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>" DESTINATION "${CMAKE_PROJECT_NAME}")
endif()

# Ship ONNX Runtime (and DirectML on Windows) next to the plugin binary.
if(WIN32)
  set(_rt_dest "${CMAKE_PROJECT_NAME}/bin/64bit")
else()
  set(_rt_dest "${CMAKE_INSTALL_LIBDIR}/obs-plugins")
endif()
foreach(_f IN LISTS ORT_RUNTIME_FILES)
  install(FILES "${_f}" DESTINATION "${_rt_dest}")
  add_custom_command(
    TARGET ${CMAKE_PROJECT_NAME}
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_f}" "$<TARGET_FILE_DIR:${CMAKE_PROJECT_NAME}>"
    VERBATIM
  )
endforeach()

# Models go in the plugin's data folder (data/models/*.onnx).
foreach(_tier small medium large)
  if(WIN32)
    install(FILES "${LONGPIPE_MODEL_DIR}/${_tier}.onnx" DESTINATION "${CMAKE_PROJECT_NAME}/data/models")
  else()
    install(FILES "${LONGPIPE_MODEL_DIR}/${_tier}.onnx" DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/obs/obs-plugins/${CMAKE_PROJECT_NAME}/models")
  endif()
endforeach()

# Licences of the bundled runtime libraries.
if(WIN32)
  install(FILES "${ORT_DIR}/LICENSE" RENAME "ONNXRuntime-LICENSE.txt" DESTINATION "${CMAKE_PROJECT_NAME}/data/licenses")
  install(FILES "${ORT_DIR}/ThirdPartyNotices.txt" RENAME "ONNXRuntime-ThirdPartyNotices.txt" DESTINATION "${CMAKE_PROJECT_NAME}/data/licenses")
  install(FILES "${DML_DIR}/LICENSE.txt" RENAME "DirectML-LICENSE.txt" DESTINATION "${CMAKE_PROJECT_NAME}/data/licenses")
  install(FILES "${DML_DIR}/ThirdPartyNotices.txt" RENAME "DirectML-ThirdPartyNotices.txt" DESTINATION "${CMAKE_PROJECT_NAME}/data/licenses")
endif()
