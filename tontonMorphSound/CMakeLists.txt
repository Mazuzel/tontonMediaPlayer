cmake_minimum_required(VERSION 3.22)

# C est requis par JUCE (bibliothèques tierces embarquées, dont lilv pour LV2).
project(tontonMorphSound VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Génère compile_commands.json (utilisé par clangd/l'éditeur).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Type de build" FORCE)
endif()

# --- Cœur : plan de capture, analyse, moteur (sans JUCE) ---------------------
add_library(tms_core STATIC
    src/core/CapturePlan.cpp
    src/core/MidiFileWriter.cpp
    src/core/Analyzer.cpp
    src/core/SamplerEngine.cpp
    src/core/FakeCapture.cpp
)
target_include_directories(tms_core PUBLIC src)
target_compile_features(tms_core PUBLIC cxx_std_20)
set_target_properties(tms_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Tests (console, sans framework externe) ---------------------------------
enable_testing()
add_executable(tms_tests tests/test_main.cpp)
target_link_libraries(tms_tests PRIVATE tms_core)
add_test(NAME core_tests COMMAND tms_tests)

# --- Plugin + outil en ligne de commande (JUCE) ------------------------------
# Désactivable pour ne construire que le cœur : -DTMS_BUILD_PLUGIN=OFF.
option(TMS_BUILD_PLUGIN "Construire le plugin et l'outil CLI (récupère JUCE)" ON)

if(TMS_BUILD_PLUGIN)
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.4
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(JUCE)

    # CLAP n'est pas encore natif dans JUCE : extension officielle free-audio.
    FetchContent_Declare(
        clap_juce_extensions
        GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
        GIT_TAG 7adee3a1bd4684d4caa5601100e364abccff4b4d
    )
    FetchContent_MakeAvailable(clap_juce_extensions)

    # Lecture/écriture des fichiers (WAV, instruments .tms), compilées dans chaque
    # cible : les modules JUCE sont des sources ajoutées au consommateur, une
    # bibliothèque intermédiaire les dupliquerait au moment de l'édition de liens.
    set(TMS_IO_SOURCES src/io/InstrumentFile.cpp src/io/AudioFileIO.cpp)

    set(TMS_FORMATS VST3 LV2 Standalone)
    if(APPLE)
        list(APPEND TMS_FORMATS AU)
    endif()

    juce_add_plugin(TontonMorphSound
        PRODUCT_NAME "tontonMorphSound"
        COMPANY_NAME "tonton"
        BUNDLE_ID "com.tonton.morphsound"
        PLUGIN_MANUFACTURER_CODE Tntn
        PLUGIN_CODE TMSd
        FORMATS ${TMS_FORMATS}
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        LV2URI "https://tonton.local/plugins/tontonMorphSound"
        VST3_CATEGORIES Instrument Sampler Mono
        COPY_PLUGIN_AFTER_BUILD FALSE)

    clap_juce_extensions_plugin(TARGET TontonMorphSound
        CLAP_ID "com.tonton.morphsound"
        CLAP_FEATURES instrument sampler mono)

    target_sources(TontonMorphSound PRIVATE
        src/plugin/PluginProcessor.cpp
        src/plugin/PluginEditor.cpp
        src/plugin/InstrumentLibrary.cpp
        ${TMS_IO_SOURCES})

    target_compile_definitions(TontonMorphSound PUBLIC
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_USE_CURL=0
        JUCE_WEB_BROWSER=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_JACK=1
        JUCE_ALSA=1)

    target_link_libraries(TontonMorphSound
        PRIVATE
            tms_core
            juce::juce_audio_utils
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags)

    # Outil CLI : génération du MIDI, analyse d'un WAV, rendu de test.
    juce_add_console_app(tms_cli)
    target_sources(tms_cli PRIVATE src/cli/main.cpp ${TMS_IO_SOURCES})
    target_compile_definitions(tms_cli PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    target_link_libraries(tms_cli
        PRIVATE tms_core juce::juce_audio_formats
        PUBLIC juce::juce_recommended_config_flags)

    # Test de fumée : processeur et éditeur réels compilés dans un exécutable
    # (le code partagé du plugin n'expose pas les en-têtes JUCE) + capture de l'interface.
    juce_add_console_app(tms_plugin_smoke)
    target_sources(tms_plugin_smoke PRIVATE
        tests/plugin_smoke.cpp
        src/plugin/PluginProcessor.cpp
        src/plugin/PluginEditor.cpp
        src/plugin/InstrumentLibrary.cpp
        ${TMS_IO_SOURCES})
    target_compile_definitions(tms_plugin_smoke PRIVATE
        JucePlugin_Name="tontonMorphSound"
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_USE_CURL=0
        JUCE_WEB_BROWSER=0)
    target_link_libraries(tms_plugin_smoke
        PRIVATE tms_core juce::juce_audio_utils
        PUBLIC juce::juce_recommended_config_flags)
endif()
