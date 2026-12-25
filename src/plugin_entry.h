#pragma once
// Entry functions of the static plugin library; clap_entry.cpp turns them into the exported
// clap_entry of the .clap, and clap-wrapper links the same library into the .vst3 / .component.

#include <clap/clap.h>

bool ocomp_entry_init(const char* pluginPath);
void ocomp_entry_deinit();
const void* ocomp_entry_get_factory(const char* factoryId);
