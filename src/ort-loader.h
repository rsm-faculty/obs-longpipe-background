#pragma once

#include <string>

// Loads ONNX Runtime from the plugin's own folder and initialises the C++ API.
// Returns false (and logs why) if it can't.
bool ort_load(std::string &error);
// True if the DirectML (graphics chip) provider is present in the loaded runtime.
bool ort_has_directml();
