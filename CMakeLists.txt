cmake_minimum_required(VERSION 3.20)
project(BroadcastDAW VERSION 6.5.0 LANGUAGES C CXX)

# BroadcastDAW — native broadcast DAW with CrossLink Direct. Own C/C++ on native OS APIs only:
# macOS: Cocoa, CoreGraphics, CoreText, CoreAudio. Windows: Win32, Direct2D, DirectWrite, WASAPI.
# No third-party libraries, no SDKs. The only external sources are CrossLink's two SHM headers in include/crosslink
# (our own code, vendored by scripts/sync_crosslink_headers.sh).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DAW_ASAN "Build with AddressSanitizer + UBSan" OFF)
option(DAW_BUILD_UI "Build the native BroadcastDAW application" ON)
set(CROSSLINK_NODE "" CACHE FILEPATH "crosslink_node used by test_daw_crosslink_256ch_bitexact (empty = search ../CrossLink/build*)")

if(DAW_ASAN AND NOT MSVC)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

if(MSVC)
    # C4324: alignas(64) padding of the SHM / ring structures is intended (cache-line separation)
    set(DAW_WARN /W4 /WX /permissive- /utf-8 /wd4324)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    # Match macOS/Linux 8 MiB main-thread stack size across all executables and tests
    add_link_options(/STACK:8388608)
else()
    set(DAW_WARN -Wall -Wextra -Wpedantic -Werror)
endif()

add_library(daw_engine STATIC
    src/core/daw_core.cpp
    src/core/crypto_primitives.cpp
    src/dsp/broadcast_eq.cpp
    src/dsp/speech_clean.cpp
    src/dsp/dynamics.cpp
    src/dsp/automix_duck.cpp
    src/dsp/channel_strip.cpp
    src/dsp/loudness_r128.cpp
    src/dsp/master_finalizer.cpp
    src/dsp/spatial_fx.cpp
    src/dsp/spatial_formats.cpp
    src/dsp/chain_fx.cpp
    src/dsp/meter_bridge.cpp
    src/control/surface_hub.cpp
    src/cfx/cfx_container.cpp
    src/cfx/cfx_host.cpp
    src/disk/wav.cpp
    src/disk/poly_wav.cpp
    src/io/chrono_stage_tandem.cpp
    src/io/crosslink_direct.cpp
    src/engine/bus_graph.cpp
    src/engine/solo_monitor.cpp
    src/engine/talkback_afv.cpp
    src/engine/cue_player.cpp
    src/engine/iso_recorder.cpp
    src/engine/snapshots_actions.cpp
    src/engine/console_cluster.cpp
    src/engine/nle_timeline.cpp
    src/engine/automation_lanes.cpp
    src/engine/offline_bounce.cpp
    src/engine/daw_patch_matrix.cpp
    src/project/show_package.cpp
    src/project/fairlight_importer.cpp
    src/engine/daw_engine.cpp
    src/ui/cfx_widgets.cpp
    src/ui/cfx_ui_shell.cpp
    src/ui/daw_matrix_view.cpp
    src/ui/daw_ui.cpp
    src/iem/iem_server.cpp
)
set(_DAW_IS_X86_64 FALSE)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64" OR CMAKE_OSX_ARCHITECTURES MATCHES "x86_64" OR (MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM64"))
    set(_DAW_IS_X86_64 TRUE)
endif()
if(_DAW_IS_X86_64)
    target_sources(daw_engine PRIVATE src/dsp/daw_simd_avx2.cpp)
    target_compile_definitions(daw_engine PUBLIC DAW_HAVE_RUNTIME_AVX2=1)
    if(MSVC)
        set_source_files_properties(src/dsp/daw_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(src/dsp/daw_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
    endif()
endif()
if(APPLE)
    target_sources(daw_engine PRIVATE src/io/audio_device_mac.cpp)
    target_link_libraries(daw_engine PUBLIC "-framework CoreAudio" "-framework CoreMIDI" "-framework CoreFoundation")
elseif(WIN32)
    target_sources(daw_engine PRIVATE src/io/audio_device_win.cpp)
    target_link_libraries(daw_engine PUBLIC ole32 shell32 avrt psapi winmm ws2_32 qwave)
else()
    target_sources(daw_engine PRIVATE src/io/audio_device_linux.cpp)
    target_link_libraries(daw_engine PUBLIC ${CMAKE_DL_LIBS})
endif()
set(_LV_SDK_INC "${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include")
foreach(_cand
    "${LANVID_SDK_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../lanvid/sdk/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")
    if(NOT _cand STREQUAL "/include" AND EXISTS "${_cand}/lanvid/fs_utf8.hpp")
        set(_LV_SDK_INC "${_cand}")
        break()
    endif()
endforeach()
target_include_directories(daw_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/src/iem ${_LV_SDK_INC})
set_target_properties(daw_engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(daw_engine PRIVATE ${DAW_WARN})
find_package(Threads REQUIRED)
target_link_libraries(daw_engine PUBLIC Threads::Threads)

add_executable(broadcastdaw_cli src/app/cli_main.cpp)
target_link_libraries(broadcastdaw_cli PRIVATE daw_engine)
target_compile_options(broadcastdaw_cli PRIVATE ${DAW_WARN})

add_executable(daw_testwav src/app/testwav_main.cpp)
target_link_libraries(daw_testwav PRIVATE daw_engine)
target_compile_options(daw_testwav PRIVATE ${DAW_WARN})

add_executable(daw_av_probe src/app/av_probe_main.cpp)
target_link_libraries(daw_av_probe PRIVATE daw_engine)
target_compile_options(daw_av_probe PRIVATE ${DAW_WARN})

add_executable(chrono_fabric_agent tools/chrono_fabric_agent_main.cpp)
target_include_directories(chrono_fabric_agent PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(chrono_fabric_agent PRIVATE ${DAW_WARN})
if(WIN32)
    target_link_libraries(chrono_fabric_agent PRIVATE ole32 ws2_32 shell32 user32 advapi32)
elseif(APPLE)
    target_link_libraries(chrono_fabric_agent PRIVATE Threads::Threads "-framework CoreAudio" "-framework CoreFoundation")
else()
    target_link_libraries(chrono_fabric_agent PRIVATE Threads::Threads)
endif()

# ChronoFX v1.1 (.cfx) Tools & Wave 0 + Wave 1 (11 Signed .cfx Capsules)
add_executable(cfx_pack tools/cfx_pack.cpp)
target_link_libraries(cfx_pack PRIVATE daw_engine)
target_compile_options(cfx_pack PRIVATE ${DAW_WARN})

add_executable(cfx_validator tools/cfx_validator.cpp)
target_link_libraries(cfx_validator PRIVATE daw_engine)
target_compile_options(cfx_validator PRIVATE ${DAW_WARN})

set(CFX_ALL_OUTPUTS "")
function(add_cfx_plugin target_name cfx_name src_file)
    add_library(${target_name} SHARED ${src_file})
    target_include_directories(${target_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_options(${target_name} PRIVATE ${DAW_WARN})
    set(out_cfx "${CMAKE_BINARY_DIR}/PlugIns_CFX/${cfx_name}.cfx")
    add_custom_command(
        OUTPUT ${out_cfx}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/PlugIns_CFX
        COMMAND $<TARGET_FILE:cfx_pack> --name ${cfx_name} --dsp $<TARGET_FILE:${target_name}> --out ${out_cfx}
        DEPENDS cfx_pack ${target_name}
        COMMENT "Packing & Ed25519-signing PlugIns_CFX/${cfx_name}.cfx"
    )
    list(APPEND CFX_ALL_OUTPUTS ${out_cfx})
    set(CFX_ALL_OUTPUTS "${CFX_ALL_OUTPUTS}" PARENT_SCOPE)
endfunction()

add_cfx_plugin(chrono_q24_dsp          ChronoQ-24                 plugins_cfx/chrono_q24/chrono_q24.cpp)
add_cfx_plugin(feedback_shield_dsp     FeedbackShield-Live        plugins_cfx/feedback_shield/feedback_shield.cpp)
add_cfx_plugin(unison_strip_73_ssl_dsp UnisonStrip-British73-SSL  plugins_cfx/unison_strip_73_ssl/unison_strip_73_ssl.cpp)
add_cfx_plugin(passive_tube_eq_dsp     PassiveTube-MasteringEQ    plugins_cfx/passive_tube_eq/passive_tube_eq.cpp)
add_cfx_plugin(stage_gate_debleed_dsp  StageGate-DeBleed          plugins_cfx/stage_gate_debleed/stage_gate_debleed.cpp)
add_cfx_plugin(split_esser_breath_dsp  SplitEsser-BreathControl   plugins_cfx/split_esser_breath/split_esser_breath.cpp)
add_cfx_plugin(comp_stress_vcapro_dsp  CompStress-VCAPro          plugins_cfx/comp_stress_vcapro/comp_stress_vcapro.cpp)
add_cfx_plugin(comp_opto_2a_dsp        CompOpto-2ADual            plugins_cfx/comp_opto_2a/comp_opto_2a.cpp)
add_cfx_plugin(comp_fet_76_dsp         CompFET-76RevSuite         plugins_cfx/comp_fet_76/comp_fet_76.cpp)
add_cfx_plugin(varimu_670_dsp          VariMu-TubeMaster670       plugins_cfx/varimu_670/varimu_670.cpp)
add_cfx_plugin(truepeak_irc5_dsp       TruePeak-MaximizerIRC5     plugins_cfx/truepeak_irc5/truepeak_irc5.cpp)
# Wave 2: 12 RX Restoration, Tonal Sculpture, API Console & Broadcast Automix Plugins (23/50 total)
add_cfx_plugin(sculptor_resguard_dsp   Sculptor-ResonanceGuard    plugins_cfx/sculptor_resguard/sculptor_resguard.cpp)
add_cfx_plugin(api_vision_strip_dsp    APIVision-PunchStrip       plugins_cfx/api_vision_strip/api_vision_strip.cpp)
add_cfx_plugin(automatch_tonal_dsp     AutoMatch-TonalRadarEQ     plugins_cfx/automatch_tonalradar/automatch_tonalradar.cpp)
add_cfx_plugin(voicepure_rxlive_dsp    VoicePure-RXLive           plugins_cfx/voicepure_rxlive/voicepure_rxlive.cpp)
add_cfx_plugin(roomdry_dereverb_dsp    RoomDry-DeReverb           plugins_cfx/roomdry_dereverb/roomdry_dereverb.cpp)
add_cfx_plugin(hum_matrix_5060_dsp     HumMatrix-5060             plugins_cfx/hum_matrix_5060/hum_matrix_5060.cpp)
add_cfx_plugin(plosive_rustle_dsp      Plosive-RustleGuard        plugins_cfx/plosive_rustleguard/plosive_rustleguard.cpp)
add_cfx_plugin(declip_declick_dsp      DeClip-DeClickRescue       plugins_cfx/declip_declick/declip_declick.cpp)
add_cfx_plugin(multiband_ott6_dsp      Multiband-OTTImpact6       plugins_cfx/multiband_ott_impact6/multiband_ott_impact6.cpp)
add_cfx_plugin(broadcast_rider_dsp     BroadcastRider-AGC         plugins_cfx/broadcast_rider_agc/broadcast_rider_agc.cpp)
add_cfx_plugin(automix64_dugan_dsp     Automix64-DuganPro         plugins_cfx/automix64_dugan/automix64_dugan.cpp)
add_cfx_plugin(transient_lowend_dsp    Transient-LowEndFocus      plugins_cfx/transient_lowend_focus/transient_lowend_focus.cpp)
# Wave 3: 11 Vocal Intonation, Tape/Tube Analog, ChronoSSM AmpCapture & Modulation Plugins (34/50 total)
add_cfx_plugin(vocal_mantra_dsp        VocalMantra-StageMix       plugins_cfx/vocal_mantra_stagemix/vocal_mantra_stagemix.cpp)
add_cfx_plugin(pitchlive_zerotune_dsp  PitchLive-ZeroTune         plugins_cfx/pitchlive_zerotune/pitchlive_zerotune.cpp)
add_cfx_plugin(harmony_microshift8_dsp Harmony-MicroShift8        plugins_cfx/harmony_microshift8/harmony_microshift8.cpp)
add_cfx_plugin(alter_formant_dsp       AlterFormant-Throat        plugins_cfx/alter_formant_throat/alter_formant_throat.cpp)
add_cfx_plugin(matrix_vocoder32_dsp    MatrixVocoder-TalkBox32    plugins_cfx/matrix_vocoder32/matrix_vocoder32.cpp)
add_cfx_plugin(tapemaster_studer_dsp   TapeMaster-OxideStuder     plugins_cfx/tapemaster_studer/tapemaster_studer.cpp)
add_cfx_plugin(decapitate5_culture_dsp Decapitate5-CultureTube    plugins_cfx/decapitate5_culture/decapitate5_culture.cpp)
add_cfx_plugin(subharmonic_bass_dsp    SubHarmonic-BassForge      plugins_cfx/subharmonic_bassforge/subharmonic_bassforge.cpp)
add_cfx_plugin(ampforge_stagerig_dsp   AmpForge-StageRigCapture   plugins_cfx/ampforge_stagerig/ampforge_stagerig.cpp)
add_cfx_plugin(dimension_chorus_dsp    Dimension-Chorus2290       plugins_cfx/dimension_chorus2290/dimension_chorus2290.cpp)
add_cfx_plugin(rhythm_mod_rack_dsp     RhythmMod-Rack             plugins_cfx/rhythm_mod_rack/rhythm_mod_rack.cpp)
# Wave 4: 11 Spatial Acoustics, Groove Echoes, Ozone-Class Mastering & Mic Phase Align (45/50 total)
add_cfx_plugin(vintagespace_verb_dsp   VintageSpace-70s80sNow     plugins_cfx/vintagespace_verb/vintagespace_verb.cpp)
add_cfx_plugin(capitol_chambers_dsp    CapitolChambers-TrueRoom   plugins_cfx/capitol_chambers_room/capitol_chambers_room.cpp)
add_cfx_plugin(conv_ir_zerolat3d_dsp   ConvIR-ZeroLat3D           plugins_cfx/conv_ir_zerolat3d/conv_ir_zerolat3d.cpp)
add_cfx_plugin(supercloud_shimmer_dsp  SuperCloud-ShimmerWarp     plugins_cfx/supercloud_shimmer/supercloud_shimmer.cpp)
add_cfx_plugin(echomaster30_groove_dsp EchoMaster30-Groove        plugins_cfx/echomaster30_groove/echomaster30_groove.cpp)
add_cfx_plugin(crystalgrain_echo_dsp   CrystalGrain-PitchEcho     plugins_cfx/crystalgrain_pitchecho/crystalgrain_pitchecho.cpp)
add_cfx_plugin(master_stabilizer_dsp   MasterOzone-StabilizerSuite plugins_cfx/master_stabilizer_suite/master_stabilizer_suite.cpp)
add_cfx_plugin(stereofield_monosafe_dsp StereoField-MonoSafe      plugins_cfx/stereofield_monosafe/stereofield_monosafe.cpp)
add_cfx_plugin(spatialsphere_ambix_dsp SpatialSphere-AmbiX3D      plugins_cfx/spatialsphere_ambix3d/spatialsphere_ambix3d.cpp)
add_cfx_plugin(r128_codec_audit_dsp    R128-CodecTonalAudit       plugins_cfx/r128_codec_audit/r128_codec_audit.cpp)
add_cfx_plugin(autoalign_micphase_dsp  AutoAlign-MicPhase         plugins_cfx/autoalign_micphase/autoalign_micphase.cpp)
# Wave 5: 5 Final Instruments & Modular Effect Rack / Broadcast Stinger (COMPLETE 50/50 .cfx Catalog!)
add_cfx_plugin(chronodrums_studio32_dsp ChronoDrums-Studio32      plugins_cfx/chronodrums_studio32/chronodrums_studio32.cpp)
add_cfx_plugin(chronosampler_ecc_dsp   ChronoSampler-ECC          plugins_cfx/chronosampler_ecc/chronosampler_ecc.cpp)
add_cfx_plugin(chronokeys_grand_dsp    ChronoKeys-GrandEPB3       plugins_cfx/chronokeys_grand_ep_b3/chronokeys_grand_ep_b3.cpp)
add_cfx_plugin(polywave_vasynth_dsp    PolyWave-VASynth           plugins_cfx/polywave_vasynth/polywave_vasynth.cpp)
add_cfx_plugin(chronorack_stinger_dsp  ChronoEffectRack-Stinger   plugins_cfx/chronoeffectrack_stinger/chronoeffectrack_stinger.cpp)

add_custom_target(cfx_all_plugins ALL DEPENDS ${CFX_ALL_OUTPUTS})

if(DAW_BUILD_UI)
    if(APPLE)
        enable_language(OBJCXX)
        add_executable(BroadcastDAW MACOSX_BUNDLE src/ui/mac/daw_mac_app.mm)
        set_target_properties(BroadcastDAW PROPERTIES
            MACOSX_BUNDLE_BUNDLE_NAME "BroadcastDAW"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.manul02.broadcastdaw"
            MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
        target_compile_options(BroadcastDAW PRIVATE ${DAW_WARN} -fobjc-arc)
        target_link_libraries(BroadcastDAW PRIVATE daw_engine "-framework Cocoa" "-framework CoreText" "-framework CoreGraphics")
    elseif(WIN32)
        add_executable(BroadcastDAW WIN32 src/ui/win/daw_win_app.cpp assets/icons/BroadcastDAW.rc)
        target_compile_options(BroadcastDAW PRIVATE ${DAW_WARN})
        target_link_libraries(BroadcastDAW PRIVATE daw_engine d2d1 dwrite shell32 shcore user32 gdi32)
        target_link_options(BroadcastDAW PRIVATE /ENTRY:mainCRTStartup)
    endif()
endif()

# ChronoFX Studio Rack v1.0 (Standalone 8-Slot Musician & Engineer Rack)
add_library(chronofx_rack_lib STATIC tools/chronofx_rack_engine.cpp)
set_target_properties(chronofx_rack_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(chronofx_rack_lib PUBLIC daw_engine)
target_include_directories(chronofx_rack_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools)
target_compile_options(chronofx_rack_lib PRIVATE ${DAW_WARN})

if(WIN32)
    add_executable(ChronoFX_Rack tools/chronofx_rack_main.cpp assets/icons/ChronoFX_Rack.rc)
    target_link_libraries(ChronoFX_Rack PRIVATE chronofx_rack_lib d2d1 dwrite user32 gdi32)
    target_compile_options(ChronoFX_Rack PRIVATE ${DAW_WARN})
else()
    add_executable(chronofx_rack tools/chronofx_rack_main.cpp)
    target_link_libraries(chronofx_rack PRIVATE chronofx_rack_lib)
    target_compile_options(chronofx_rack PRIVATE ${DAW_WARN})
endif()

# ChronoFX.clap — Sovereign MIT CLAP v1.2 Multi-Plugin Bridge (all 50/50 .cfx plugins)
add_library(ChronoFX_clap MODULE src/cfx/clap_bridge/chronofx_clap_bridge.cpp)
target_link_libraries(ChronoFX_clap PRIVATE daw_engine)
if(NOT WIN32)
    target_link_libraries(ChronoFX_clap PRIVATE ${CMAKE_DL_LIBS})
endif()
target_compile_options(ChronoFX_clap PRIVATE ${DAW_WARN})
set_target_properties(ChronoFX_clap PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    PREFIX ""
    OUTPUT_NAME "ChronoFX"
    SUFFIX ".clap"
)

enable_testing()
add_subdirectory(tests)
