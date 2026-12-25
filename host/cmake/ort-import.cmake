set(ort_headers "$ENV{SHERPA_ONNXRUNTIME_INCLUDE_DIR}")
set(ort_bin "$ENV{SHERPA_ONNXRUNTIME_LIB_DIR}")
foreach(path "${ort_headers}/onnxruntime_cxx_api.h" "${ort_bin}/onnxruntime.dll" "${ort_bin}/onnxruntime.lib")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing pinned ONNX Runtime dependency: ${path}")
  endif()
endforeach()
if(NOT TARGET onnxruntime)
  add_library(onnxruntime SHARED IMPORTED GLOBAL)
  set_target_properties(onnxruntime PROPERTIES
    IMPORTED_LOCATION "${ort_bin}/onnxruntime.dll"
    IMPORTED_IMPLIB "${ort_bin}/onnxruntime.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${ort_headers}")
endif()
set(onnxruntime_SOURCE_DIR "${ORT}")
set(onnxruntime_lib_files onnxruntime)
