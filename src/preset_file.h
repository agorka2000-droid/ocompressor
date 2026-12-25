#pragma once
// Saved settings: the state a project stores, and the .fxp / .fxb preset files of the original
// VST2 plug-in, which this one reads and writes.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ocomp
{

using ParamValues = std::vector<std::pair<uint32_t, double>>; ///< id, host value

/// Things the editor keeps in the project; not parameters.
constexpr uint32_t kStateShowInput = 10001, kStateShowOutput = 10002; ///< the level graph
constexpr uint32_t kStatePreset = 10003; ///< the factory preset last chosen, -1: none

std::string WriteState(const ParamValues& values);
/// False if the bytes are not a state of this plug-in. Ids it does not know are kept in `values`.
bool ReadState(const std::string& bytes, ParamValues& values);

/// A preset file for this and the original plug-in. `norm`: kLegacyParams values, 0..1.
std::string WriteFxp(const std::vector<float>& norm, const std::string& name);
/// Reads an .fxp, or the current program of an .fxb. On failure `error` says why, for people.
bool ReadPreset(const std::string& bytes, std::vector<float>& norm, std::string& name, std::string& error);

} // namespace ocomp
