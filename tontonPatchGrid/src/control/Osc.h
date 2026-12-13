#pragma once

// Osc.h — lecture d'un message OSC 1.0 (sans JUCE, sans réseau).
//
// Juste ce que TLM envoie : un message par datagramme, arguments entiers
// (`i`), flottants (`f`) et chaînes (`s`). Un bundle (`#bundle`), un type
// inconnu ou un message tronqué sont refusés.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace up {

using OscArg = std::variant<int32_t, float, std::string>;

struct OscMessage {
    std::string         address;
    std::vector<OscArg> args;
};

std::optional<OscMessage> parseOsc(const uint8_t* data, size_t size);

// Construit un message (tests, outils).
std::vector<uint8_t> encodeOsc(const OscMessage& message);

} // namespace up
