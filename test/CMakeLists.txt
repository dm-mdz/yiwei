# ============================================================================
# test/ — Yiwei_C 单元测试与冒烟套件（CTest）
# ============================================================================

add_executable(test_w0_proto_smoke
  test_w0_proto_smoke.c
)
target_include_directories(test_w0_proto_smoke PRIVATE
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/src/proto"
)
target_link_libraries(test_w0_proto_smoke PRIVATE dm_static dm_plug_static)
yw_apply_strict_flags(test_w0_proto_smoke)
add_test(NAME test_w0_proto_smoke COMMAND test_w0_proto_smoke)

if(YW_BUILD_IME_DAEMON)
add_executable(test_w1a_core
  test_w1a_core.c
)
target_link_libraries(test_w1a_core PRIVATE yiwei_core)
yw_apply_strict_flags(test_w1a_core)
add_test(NAME test_w1a_core COMMAND test_w1a_core)

add_executable(test_engine
  ime/test_engine.c
)
target_link_libraries(test_engine PRIVATE yiwei_core)
yw_apply_strict_flags(test_engine)
add_test(NAME test_engine
  COMMAND test_engine
          "${YW_RIME_DATA_DIR}"
          "${CMAKE_BINARY_DIR}/test_tmp/engine_user"
          "${CMAKE_CURRENT_SOURCE_DIR}/ime/sentences.tsv")

add_executable(test_cand_pipe
  ime/test_cand_pipe.c
)
target_link_libraries(test_cand_pipe PRIVATE yiwei_core)
yw_apply_strict_flags(test_cand_pipe)
add_test(NAME test_cand_pipe
  COMMAND test_cand_pipe
          "${YW_RIME_DATA_DIR}"
          "${CMAKE_BINARY_DIR}/test_tmp/cand_pipe_user")

add_executable(test_w1b_ipc
  ime/test_w1b_ipc.c
)
target_link_libraries(test_w1b_ipc PRIVATE yiwei_core)
yw_apply_strict_flags(test_w1b_ipc)
add_test(NAME test_w1b_ipc
  COMMAND test_w1b_ipc
          "${YW_RIME_DATA_DIR}"
          "${CMAKE_BINARY_DIR}/test_tmp/w1b_ipc_user")

add_test(NAME test_yiwei_d_version COMMAND $<TARGET_FILE:yiwei_d> --version)
add_test(NAME test_yiwei_d_snapshot
  COMMAND $<TARGET_FILE:yiwei_d>
          --snapshot
          --rime-dir "${YW_RIME_DATA_DIR}"
          --data-dir "${CMAKE_BINARY_DIR}/test_tmp/snapshot_data")

add_executable(test_hotkey
  voice/test_hotkey.c
)
target_link_libraries(test_hotkey PRIVATE yiwei_core)
yw_apply_strict_flags(test_hotkey)
add_test(NAME test_hotkey COMMAND test_hotkey)

add_executable(test_manifest
  voice/test_manifest.c
)
target_link_libraries(test_manifest PRIVATE yiwei_core)
yw_apply_strict_flags(test_manifest)
add_test(NAME test_manifest COMMAND test_manifest)

add_executable(test_audio_asr
  voice/test_audio_asr.c
)
target_link_libraries(test_audio_asr PRIVATE yiwei_core)
yw_apply_strict_flags(test_audio_asr)
add_test(NAME test_audio_asr COMMAND test_audio_asr)

add_executable(test_asr_remote
  voice/test_asr_remote.c
)
target_link_libraries(test_asr_remote PRIVATE yiwei_core)
if(WIN32)
  target_link_libraries(test_asr_remote PRIVATE ws2_32)
endif()
yw_apply_strict_flags(test_asr_remote)
add_test(NAME test_asr_remote COMMAND test_asr_remote)

add_executable(test_voice_pipe
  voice/test_voice_pipe.c
)
target_link_libraries(test_voice_pipe PRIVATE yiwei_core)
yw_apply_strict_flags(test_voice_pipe)
add_test(NAME test_voice_pipe COMMAND test_voice_pipe "${YW_RIME_DATA_DIR}")

add_executable(test_updater
  updater/test_updater.c
)
target_link_libraries(test_updater PRIVATE yiwei_core)
yw_apply_strict_flags(test_updater)
add_test(NAME test_updater COMMAND test_updater)

add_executable(test_p2_sup
  test_p2_sup.c
)
target_link_libraries(test_p2_sup PRIVATE yiwei_core)
yw_apply_strict_flags(test_p2_sup)
add_test(NAME test_p2_sup COMMAND test_p2_sup)

add_executable(test_sc_p2
  test_sc_p2.c
)
target_link_libraries(test_sc_p2 PRIVATE yiwei_core)
yw_apply_strict_flags(test_sc_p2)
add_test(NAME test_sc_p2 COMMAND test_sc_p2 "${YW_RIME_DATA_DIR}")
endif()

add_executable(test_share_loopback
  test_share_loopback.c
)
target_link_libraries(test_share_loopback PRIVATE yiwei_share_core)
yw_apply_strict_flags(test_share_loopback)
add_test(NAME test_share_loopback
  COMMAND test_share_loopback
          $<TARGET_FILE:yiwei_share_d>
          "${CMAKE_BINARY_DIR}/test_tmp/share_loopback")

add_executable(test_capture
  test_capture.c
)
target_link_libraries(test_capture PRIVATE yiwei_capture_core)
yw_apply_strict_flags(test_capture)
add_test(NAME test_capture
  COMMAND test_capture
          "${CMAKE_BINARY_DIR}/test_tmp/capture_test")

if(UNIX AND TARGET yw_shell_ipc AND TARGET yiwei_d)
  find_package(Threads REQUIRED)
  add_executable(test_shell_ipc
    shell/test_shell_ipc.c
  )
  target_include_directories(test_shell_ipc PRIVATE
    "${CMAKE_SOURCE_DIR}/src/proto"
  )
  # 严格仅链接 yw_shell_ipc (-> dm_plug_static) + Threads，编译期物理证明零 dm_static / 零 libuv / 零 librime
  target_link_libraries(test_shell_ipc PRIVATE yw_shell_ipc Threads::Threads)
  yw_apply_strict_flags(test_shell_ipc)
  add_test(NAME test_shell_ipc
    COMMAND test_shell_ipc
            $<TARGET_FILE:yiwei_d>
            "${YW_RIME_DATA_DIR}"
            "${CMAKE_BINARY_DIR}/test_tmp/shell_ipc_work")
endif()

if(TARGET yiwei_tools_core AND TARGET yw_shell_ipc)
  add_executable(test_tools_svc
    test_tools_svc.c
  )
  target_link_libraries(test_tools_svc PRIVATE yiwei_tools_core yw_shell_ipc)
  yw_apply_strict_flags(test_tools_svc)
  add_test(NAME test_tools_svc COMMAND test_tools_svc)
endif()
