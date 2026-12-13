cmake_minimum_required(VERSION 3.22)

# C est requis par JUCE (bibliothèques tierces embarquées, dont lilv pour LV2).
project(tontonPatchGrid VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Génère compile_commands.json (utilisé par clangd/l'éditeur).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Type de build" FORCE)
endif()

# --- Dépendances -------------------------------------------------------------
# Le cœur ne dépend que de nlohmann/json. FIND_PACKAGE_ARGS utilise une version
# installée sur le système si elle existe, sinon on la récupère (build offline
# possible après un premier fetch).
include(FetchContent)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
    FIND_PACKAGE_ARGS NAMES nlohmann_json
)
FetchContent_MakeAvailable(nlohmann_json)

# --- Cœur : modèle + persistance (sans JUCE, sans audio) ---------------------
add_library(tontonPatchGrid_core STATIC
    src/model/RackEditing.cpp
    src/persistence/RackSerializer.cpp
    src/persistence/Bundle.cpp
    src/control/Osc.cpp
    src/control/RemoteControl.cpp
)
target_include_directories(tontonPatchGrid_core PUBLIC src)
target_link_libraries(tontonPatchGrid_core PUBLIC nlohmann_json::nlohmann_json)
target_compile_features(tontonPatchGrid_core PUBLIC cxx_std_20)

# --- Tests (console, sans framework externe) ---------------------------------
enable_testing()
add_executable(tontonPatchGrid_tests tests/test_main.cpp)
target_link_libraries(tontonPatchGrid_tests PRIVATE tontonPatchGrid_core)
add_test(NAME core_tests COMMAND tontonPatchGrid_tests)
add_executable(tontonPatchGrid_remote_tests tests/remote_tests.cpp)
target_link_libraries(tontonPatchGrid_remote_tests PRIVATE tontonPatchGrid_core)
add_test(NAME remote_tests COMMAND tontonPatchGrid_remote_tests)

# --- Phase 2 : moteur audio (JUCE) -------------------------------------------
# Désactivable pour ne construire que le cœur : -DPATCH_GRID_BUILD_ENGINE=OFF.
option(PATCH_GRID_BUILD_ENGINE "Construire le moteur audio et l'hôte (récupère JUCE)" ON)

if(PATCH_GRID_BUILD_ENGINE)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.15
        GIT_SHALLOW TRUE
        FIND_PACKAGE_ARGS 8.0.15 NAMES JUCE
    )
    FetchContent_MakeAvailable(JUCE)

    # Les modules JUCE sont compilés une seule fois dans cette bibliothèque,
    # partagée par le moteur, l'hôte et les tests. Les définitions et includes
    # (y compris ceux des modules) sont republiés via INTERFACE.
    add_library(tontonPatchGrid_juce STATIC)
    target_link_libraries(tontonPatchGrid_juce
        PRIVATE
            juce::juce_audio_utils
        PUBLIC
            juce::juce_recommended_config_flags
    )
    target_compile_definitions(tontonPatchGrid_juce
        PRIVATE
            JUCE_PLUGINHOST_VST3=1
            JUCE_PLUGINHOST_LV2=1
            JUCE_JACK=1
            JUCE_ALSA=1
            JUCE_JACK_CLIENT_NAME="tontonPatchGrid"
            JUCE_USE_CURL=0
            JUCE_WEB_BROWSER=0
            JUCE_STANDALONE_APPLICATION=1
        INTERFACE
            $<TARGET_PROPERTY:tontonPatchGrid_juce,COMPILE_DEFINITIONS>
    )
    target_include_directories(tontonPatchGrid_juce
        INTERFACE $<TARGET_PROPERTY:tontonPatchGrid_juce,INCLUDE_DIRECTORIES>)

    # Moteur : résolution des plugins, graphe du rack, device.
    add_library(tontonPatchGrid_engine STATIC
        src/engine/AudioDevices.cpp
        src/engine/Engine.cpp
        src/engine/PluginResolver.cpp
        src/engine/ParallelRack.cpp
        src/engine/RackGraph.cpp
    )
    target_link_libraries(tontonPatchGrid_engine PUBLIC tontonPatchGrid_core tontonPatchGrid_juce)

    # Hôte console (sans interface).
    add_executable(tontonPatchGrid_host src/host/Main.cpp)
    target_link_libraries(tontonPatchGrid_host PRIVATE tontonPatchGrid_engine)

    # Application : la patch grid.
    add_executable(tontonPatchGrid
        src/app/Main.cpp
        src/app/MainComponent.cpp
        src/app/PluginCatalog.cpp
        src/app/PluginWindows.cpp
        src/app/RackDocument.cpp
        src/app/RackGrid.cpp
        src/app/TlmLink.cpp
    )
    target_link_libraries(tontonPatchGrid PRIVATE tontonPatchGrid_engine)

    # Tests du moteur (hors ligne, sans device).
    add_executable(tontonPatchGrid_engine_tests tests/engine_tests.cpp)
    target_link_libraries(tontonPatchGrid_engine_tests PRIVATE tontonPatchGrid_engine)
    add_test(NAME engine_tests COMMAND tontonPatchGrid_engine_tests)
endif()
