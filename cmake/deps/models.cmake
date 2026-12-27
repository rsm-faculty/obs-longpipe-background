# Downloads Longpipe's official ONNX matting models (MIT licence, https://longpipe.dev).
include_guard(GLOBAL)

set(LONGPIPE_MODEL_VERSION 0.0.5)
set(LONGPIPE_BASE "https://cdn.longpipe.dev/models/v/${LONGPIPE_MODEL_VERSION}/onnx")
set(LONGPIPE_MODEL_DIR "${CMAKE_BINARY_DIR}/models")

function(longpipe_model tier sha)
  set(_dest "${LONGPIPE_MODEL_DIR}/${tier}.onnx")
  if(NOT EXISTS "${_dest}")
    message(STATUS "Downloading Longpipe ${tier} model")
    file(DOWNLOAD "${LONGPIPE_BASE}/${tier}/matting_landscape.onnx" "${_dest}" EXPECTED_HASH SHA256=${sha} STATUS _st)
    list(GET _st 0 _code)
    if(NOT _code EQUAL 0)
      file(REMOVE "${_dest}")
      message(FATAL_ERROR "Model download failed: ${tier} (${_st})")
    endif()
  endif()
endfunction()

longpipe_model(small e6aca89d9df1cfe26670693eaf138d615b3b74979fe613f8f0195e9f5da14a90)
longpipe_model(medium a0b385d6690b2d08c1e393ff2258b6f3b3065d8bee0f1ff0f0ce2d68a0ce0cf7)
longpipe_model(large 2dab0b195cd712477a1549d38465e28dcca4ad05efe407c9406f08caa6c6e4da)
