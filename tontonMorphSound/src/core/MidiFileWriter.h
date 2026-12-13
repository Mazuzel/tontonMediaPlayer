#pragma once

#include "core/CapturePlan.h"

#include <cstdint>
#include <vector>

namespace tms
{

// Génère le fichier MIDI standard (format 0) correspondant au plan de capture.
// Tempo fixe à 120 BPM : les positions en secondes tombent sur des ticks exacts,
// quel que soit le tempo du projet tant que l'hôte respecte le tempo du fichier.
std::vector<std::uint8_t> writeCaptureMidi (const CapturePlan& plan);

constexpr int kMidiPpq = 960;
constexpr double kMidiBpm = 120.0;

} // namespace tms
