// tonic2 version. Kept equal to project(VERSION) in CMakeLists.txt (engine_tests checks it).
// Semantic versioning: before 1.0, minor versions may change the API; see CHANGELOG.md.
#pragma once

#define TONIC2_VERSION_MAJOR 0
#define TONIC2_VERSION_MINOR 1
#define TONIC2_VERSION_PATCH 0
#define TONIC2_VERSION_STRING "0.1.0"

namespace tonic {
inline constexpr int kVersionMajor = TONIC2_VERSION_MAJOR;
inline constexpr int kVersionMinor = TONIC2_VERSION_MINOR;
inline constexpr int kVersionPatch = TONIC2_VERSION_PATCH;
inline constexpr const char* kVersionString = TONIC2_VERSION_STRING;
}  // namespace tonic
