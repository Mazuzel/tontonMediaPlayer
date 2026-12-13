#pragma once

#include "core/Instrument.h"

#include <string>

namespace tms::io
{

// Format .tms : un seul fichier, facile à copier sur la machine de scène.
//   "TMS1" | taille JSON (u32 LE) | JSON (métadonnées, plan, zones)
//   puis pour chaque bloc audio : taille (u32 LE) | FLAC mono 24 bits
constexpr const char* kInstrumentExtension = ".tms";

bool saveInstrument (const Instrument& instrument, const std::string& path, std::string& error);
bool loadInstrument (const std::string& path, Instrument& out, std::string& error);

} // namespace tms::io
