# Downloads the official prebuilt ONNX Runtime for the current platform.
# Windows: DirectML package (runs on any DirectX 12 graphics chip, falls back to CPU).
# Linux: CPU package (used for compile checks and Linux users).
include_guard(GLOBAL)

set(ORT_VERSION 1.24.4)
set(DML_VERSION 1.15.4)
set(_ort_root "${CMAKE_BINARY_DIR}/deps")

function(_ort_fetch url sha dest)
  if(NOT EXISTS "${dest}")
    message(STATUS "Downloading ${url}")
    file(DOWNLOAD "${url}" "${dest}" EXPECTED_HASH SHA256=${sha} STATUS _st TLS_VERIFY ON)
    list(GET _st 0 _code)
    if(NOT _code EQUAL 0)
      file(REMOVE "${dest}")
      message(FATAL_ERROR "Download failed: ${url} (${_st})")
    endif()
  endif()
endfunction()

if(WIN32)
  set(_ort_zip "${_ort_root}/ort-dml-${ORT_VERSION}.zip")
  set(_dml_zip "${_ort_root}/directml-${DML_VERSION}.zip")
  _ort_fetch(
    "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/${ORT_VERSION}/microsoft.ml.onnxruntime.directml.${ORT_VERSION}.nupkg"
    57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681
    "${_ort_zip}"
  )
  _ort_fetch(
    "https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/${DML_VERSION}/microsoft.ai.directml.${DML_VERSION}.nupkg"
    4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9
    "${_dml_zip}"
  )
  set(ORT_DIR "${_ort_root}/ort-dml-${ORT_VERSION}")
  set(DML_DIR "${_ort_root}/directml-${DML_VERSION}")
  if(NOT EXISTS "${ORT_DIR}/build/native/include/onnxruntime_c_api.h")
    file(ARCHIVE_EXTRACT INPUT "${_ort_zip}" DESTINATION "${ORT_DIR}")
  endif()
  if(NOT EXISTS "${DML_DIR}/bin/x64-win/DirectML.dll")
    file(ARCHIVE_EXTRACT INPUT "${_dml_zip}" DESTINATION "${DML_DIR}")
  endif()
  set(ORT_INCLUDE_DIR "${ORT_DIR}/build/native/include")
  set(ORT_RUNTIME_FILES "${ORT_DIR}/runtimes/win-x64/native/onnxruntime.dll" "${DML_DIR}/bin/x64-win/DirectML.dll")
elseif(UNIX AND NOT APPLE)
  set(_ort_tgz "${_ort_root}/onnxruntime-linux-x64-${ORT_VERSION}.tgz")
  _ort_fetch(
    "https://github.com/microsoft/onnxruntime/releases/download/v${ORT_VERSION}/onnxruntime-linux-x64-${ORT_VERSION}.tgz"
    3a211fbea252c1e66290658f1b735b772056149f28321e71c308942cdb54b747
    "${_ort_tgz}"
  )
  set(ORT_DIR "${_ort_root}/onnxruntime-linux-x64-${ORT_VERSION}")
  if(NOT EXISTS "${ORT_DIR}/include/onnxruntime_c_api.h")
    file(ARCHIVE_EXTRACT INPUT "${_ort_tgz}" DESTINATION "${_ort_root}")
  endif()
  set(ORT_INCLUDE_DIR "${ORT_DIR}/include")
  set(ORT_RUNTIME_FILES "${ORT_DIR}/lib/libonnxruntime.so.${ORT_VERSION}")
else()
  message(FATAL_ERROR "macOS is not supported yet")
endif()
