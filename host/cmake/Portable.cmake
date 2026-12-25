install(TARGETS RobotHost RUNTIME DESTINATION .)
install(FILES ${deploy_dlls} DESTINATION .)
install(FILES $<TARGET_FILE:sherpa-onnx-c-api> DESTINATION . COMPONENT OfflineSpeech)
install(FILES "${DEPS}/face_detection_yunet_2023mar.onnx"
              "${DEPS}/face_recognition_sface_2021dec.onnx" DESTINATION models)
foreach(item encoder-epoch-99-avg-1.int8.onnx decoder-epoch-99-avg-1.onnx
             joiner-epoch-99-avg-1.int8.onnx tokens.txt)
  install(FILES "${DEPS}/${ZIPFORMER}/${item}" DESTINATION "models/${ZIPFORMER}" COMPONENT OfflineSpeech)
endforeach()
foreach(pkg sherpa-onnx-1.13.0 onnxruntime-win-x64-1.23.2 libjpeg-turbo-3.1.2
    mbedtls-3.6.8 json-3.12.0 kaldi-native-fbank-1.22.3 kaldi-decoder-0.3.0
    kaldifst-1.8.0 eigen-5.0.1 openfst-1.8.5-2026-04-11 simple-sentencepiece-0.7
    kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec)
  file(GLOB licenses LIST_DIRECTORIES false "${DEPS}/${pkg}/LICENSE*" "${DEPS}/${pkg}/COPYING*"
       "${DEPS}/${pkg}/README.ijg" "${DEPS}/${pkg}/ThirdPartyNotices.txt" "${DEPS}/${pkg}/LICENSES/*")
  if(pkg MATCHES "^(sherpa-|kaldi|eigen-|openfst-|simple-sentencepiece-|kissfft-)")
    install(FILES ${licenses} DESTINATION "licenses/${pkg}" COMPONENT OfflineSpeech)
  else()
    install(FILES ${licenses} DESTINATION "licenses/${pkg}")
  endif()
endforeach()
install(FILES "${DEPS}/yunet.license" "${DEPS}/sface.license" DESTINATION licenses)
install(FILES "${DEPS}/${ZIPFORMER}/README.md" DESTINATION licenses RENAME zipformer-license.txt COMPONENT OfflineSpeech)
