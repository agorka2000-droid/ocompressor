#pragma once
// The presets that came with the original plug-in.

#include "params.h"

namespace ocomp
{

struct FactoryPreset
{
    const char* group;
    const char* name;
    float norm[kLegacyParams]; ///< the original's 0..1 values
};

int FactoryPresetCount();
/// Sorted by group. nullptr out of range.
const FactoryPreset* GetFactoryPreset(int index);

} // namespace ocomp
