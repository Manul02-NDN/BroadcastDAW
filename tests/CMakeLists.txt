# BroadcastDAW tests (ctest)

set(DAW_NODE "${CROSSLINK_NODE}")
if(NOT DAW_NODE)
    foreach(cand ../CrossLink/build-mac/crosslink_node ../CrossLink/build-win/Release/crosslink_node.exe ../CrossLink/build/Release/crosslink_node.exe ../CrossLink/build/crosslink_node ../Apps/CrossLink/crosslink_node.exe)
        if(EXISTS "${CMAKE_SOURCE_DIR}/${cand}")
            get_filename_component(DAW_NODE "${CMAKE_SOURCE_DIR}/${cand}" ABSOLUTE)
            break()
        endif()
    endforeach()
endif()
message(STATUS "crosslink_node for the tests: ${DAW_NODE}")

foreach(t test_daw_disk_and_dsp test_daw_ui_all_controls_bound test_broadcast_rcu_and_buses test_rf64_preroll_and_vsc test_broadcast_eq_and_clean test_automixer_rider_and_ducking test_loudness_r128_and_true_peak test_master_finalizer_and_limiter test_spatial_fx_and_av_bridge test_daw_crosslink_256ch_bitexact test_u4_tandem_and_disk_guard)
    add_executable(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE daw_engine)
    target_compile_options(${t} PRIVATE ${DAW_WARN})
    add_test(NAME ${t} COMMAND ${t})
    set_tests_properties(${t} PROPERTIES ENVIRONMENT "CROSSLINK_NODE=${DAW_NODE};DAW_AV_PROBE=$<TARGET_FILE:daw_av_probe>" RUN_SERIAL TRUE TIMEOUT 180)
endforeach()

# license policy: sources (GPL/LGPL/AGPL markers, SDK files, third-party fetches) and binaries (linked libraries)
if(WIN32)
    add_test(NAME check_license_compliance
             COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/scripts/check_license_compliance.ps1
                     -Source ${CMAKE_SOURCE_DIR} -Build ${CMAKE_BINARY_DIR})
else()
    add_test(NAME check_license_compliance COMMAND sh ${CMAKE_SOURCE_DIR}/scripts/check_license_compliance.sh ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR})
endif()
