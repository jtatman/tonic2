// Variations in parameter space (M14): mutate, morph, breed and the random draw behind "inpaint".
//
// All operations work on a preset's values (one per layout parameter, in parameter units) in each
// parameter's normalised coordinate: linear in [min, max], or logarithmic for log parameters (the same
// mapping as the UI knobs, tonic/ui/surface.hpp). So "move 10 %" means 10 % of a knob's travel, and a
// cutoff morphs geometrically, not linearly in Hz. Locked parameters are never changed.
//
// Deterministic: every random operation takes a seed and uses a portable generator (splitmix64 and
// Box-Muller), so the same seed gives the same variant on every platform. No rendering happens here;
// tonic/analysis/variations.hpp measures variants and keeps them within bounds of the source's sound.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "params.hpp"

namespace tonic::engine {

inline float normalized(const ParamSpec& p, float v) {
  if (p.max <= p.min) return 0.f;
  v = std::clamp(v, p.min, p.max);
  if (p.log && p.min > 0.f) return std::log(v / p.min) / std::log(p.max / p.min);
  return (v - p.min) / (p.max - p.min);
}
inline float denormalized(const ParamSpec& p, float t) {
  t = std::clamp(t, 0.f, 1.f);
  if (p.log && p.min > 0.f) return p.min * std::pow(p.max / p.min, t);
  return p.min + t * (p.max - p.min);
}

// splitmix64: tiny, portable, good enough for musical randomness.
class VariationRng {
 public:
  explicit VariationRng(uint64_t seed) : s_(seed ^ 0x9E3779B97F4A7C15ull) {}
  uint64_t next() {
    uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double uniform() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }
  double normal() {
    double u1 = uniform();
    while (u1 <= 1e-300) u1 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * uniform());
  }

 private:
  uint64_t s_;
};

// Locks by parameter name (unknown names are ignored).
inline std::vector<bool> lockByName(const Layout& layout, const std::vector<std::string>& names) {
  std::vector<bool> locked(layout.params.size(), false);
  for (size_t i = 0; i < layout.params.size(); ++i)
    for (const auto& n : names) locked[i] = locked[i] || layout.params[i].name == n;
  return locked;
}

// Gain-like parameters ("level", "output", "input", "volume", "gain"): variations leave them alone by
// default, so a variant differs in character rather than simply in loudness.
inline std::vector<bool> defaultLocks(const Layout& layout) {
  return lockByName(layout, {"level", "output", "input", "volume", "gain"});
}

namespace detail {
inline bool isLocked(const std::vector<bool>& locked, size_t i) { return i < locked.size() && locked[i]; }
}

// Each unlocked parameter moves by a normal step of `amount` (standard deviation, normalised units).
inline std::vector<float> mutate(const Layout& layout, std::vector<float> values, double amount, uint64_t seed,
                                 const std::vector<bool>& locked = {}) {
  VariationRng rng(seed);
  for (size_t i = 0; i < layout.params.size() && i < values.size(); ++i) {
    const double step = rng.normal() * amount;  // drawn for every parameter: locks do not shift the sequence
    if (detail::isLocked(locked, i)) continue;
    const auto& p = layout.params[i];
    values[i] = denormalized(p, static_cast<float>(normalized(p, values[i]) + step));
  }
  return values;
}

// Straight line from a (t = 0) to b (t = 1) in normalised coordinates.
inline std::vector<float> morph(const Layout& layout, const std::vector<float>& a, const std::vector<float>& b, double t,
                                const std::vector<bool>& locked = {}) {
  std::vector<float> v = a;
  for (size_t i = 0; i < layout.params.size() && i < a.size() && i < b.size(); ++i) {
    if (detail::isLocked(locked, i)) continue;
    const auto& p = layout.params[i];
    v[i] = denormalized(p, static_cast<float>((1.0 - t) * normalized(p, a[i]) + t * normalized(p, b[i])));
  }
  return v;
}

// Uniform crossover: each unlocked parameter comes from a or b at random, then a small mutation.
inline std::vector<float> breed(const Layout& layout, const std::vector<float>& a, const std::vector<float>& b, uint64_t seed,
                                double mutation = 0.03, const std::vector<bool>& locked = {}) {
  VariationRng rng(seed);
  std::vector<float> v = a;
  for (size_t i = 0; i < layout.params.size() && i < a.size() && i < b.size(); ++i) {
    const bool fromB = rng.uniform() < 0.5;
    if (!detail::isLocked(locked, i) && fromB) v[i] = b[i];
  }
  return mutation > 0.0 ? mutate(layout, v, mutation, seed ^ 0xB5EEDull, locked) : v;
}

// The random draw behind inpainting: every unlocked parameter anywhere in its range.
inline std::vector<float> resampleUnlocked(const Layout& layout, std::vector<float> values, const std::vector<bool>& locked,
                                           uint64_t seed) {
  VariationRng rng(seed);
  for (size_t i = 0; i < layout.params.size() && i < values.size(); ++i) {
    const double u = rng.uniform();
    if (!detail::isLocked(locked, i)) values[i] = denormalized(layout.params[i], static_cast<float>(u));
  }
  return values;
}

// Largest move of any parameter between two presets, normalised units.
inline double maxNormalizedChange(const Layout& layout, const std::vector<float>& a, const std::vector<float>& b) {
  double m = 0.0;
  for (size_t i = 0; i < layout.params.size() && i < a.size() && i < b.size(); ++i)
    m = std::max(m, double(std::fabs(normalized(layout.params[i], a[i]) - normalized(layout.params[i], b[i]))));
  return m;
}

}  // namespace tonic::engine
