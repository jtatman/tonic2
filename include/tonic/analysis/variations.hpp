// Measured variations (M14): variants of a preset that stay within stated bounds of the source's sound.
//
// The parameter-space operations are in tonic/engine/variations.hpp. Here every candidate is rendered
// (the patch's own event script, as for sound matching) and measured with computeFeatures; it is kept only
// if each feature stays within its bound of the source's:
//
//   level (RMS)            +/- levelDb               spectral flatness   +/- flatness
//   brightness (centroid)  +/- brightnessOct octaves  band energy shares  +/- bandShare each (4 bands)
//   attack time            +/- attackOct octaves (attacks under 2 ms count as 2 ms)
//   sustain ratio          +/- sustain               tail level          +/- tailDb
//
// boundsRatio() is the largest deviation divided by its bound: <= 1 means inside every bound. vary()
// samples mutations and shrinks its step after rejections; inpaint() redraws the unlocked parameters
// anywhere in their ranges and, when the draw sounds too different, pulls it back towards the source by
// bisection to the farthest point inside the bounds. morphMeasured() and breedMeasured() check against the
// hull of both endpoints instead.
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "../engine/variations.hpp"
#include "features.hpp"
#include "match.hpp"

namespace tonic::analysis {

struct FeatureBounds {
  double levelDb = 3.0;
  double brightnessOct = 0.5;
  double flatness = 0.1;
  double bandShare = 0.12;
  double attackOct = 1.0;
  double sustain = 0.2;
  double tailDb = 12.0;
};

struct BoundsCheck {
  double ratio = 0.0;     // largest deviation / its bound (<= 1: within every bound)
  std::string worst;      // the feature that sets the ratio
};

inline BoundsCheck boundsRatio(const AudioFeatures& s, const AudioFeatures& v, const FeatureBounds& b) {
  BoundsCheck r;
  auto consider = [&](const char* name, double dev, double bound) {
    const double q = std::fabs(dev) / bound;
    if (q > r.ratio) { r.ratio = q; r.worst = name; }
  };
  consider("level", v.rmsDb - s.rmsDb, b.levelDb);
  consider("brightness", std::log2(std::max(v.centroidHz, 1.0) / std::max(s.centroidHz, 1.0)), b.brightnessOct);
  consider("flatness", v.flatness - s.flatness, b.flatness);
  consider("low band", v.bandLow - s.bandLow, b.bandShare);
  consider("low-mid band", v.bandLowMid - s.bandLowMid, b.bandShare);
  consider("high-mid band", v.bandHighMid - s.bandHighMid, b.bandShare);
  consider("high band", v.bandHigh - s.bandHigh, b.bandShare);
  consider("attack", std::log2(std::max(v.attackMs, 2.0) / std::max(s.attackMs, 2.0)), b.attackOct);
  consider("sustain", v.sustainRatio - s.sustainRatio, b.sustain);
  consider("tail", std::max(v.tailDb, -80.0) - std::max(s.tailDb, -80.0), b.tailDb);
  return r;
}

// Within the hull of two endpoints (each feature between theirs, widened by half its bound).
inline BoundsCheck hullRatio(const AudioFeatures& a, const AudioFeatures& c, const AudioFeatures& v, const FeatureBounds& b) {
  BoundsCheck r;
  auto consider = [&](const char* name, double x, double lo, double hi, double bound) {
    if (lo > hi) std::swap(lo, hi);
    const double out = x < lo ? lo - x : x > hi ? x - hi : 0.0;
    const double q = out / (0.5 * bound);
    if (q > r.ratio) { r.ratio = q; r.worst = name; }
  };
  auto oct = [](double hz) { return std::log2(std::max(hz, 1.0)); };
  consider("level", v.rmsDb, a.rmsDb, c.rmsDb, b.levelDb);
  consider("brightness", oct(v.centroidHz), oct(a.centroidHz), oct(c.centroidHz), b.brightnessOct);
  consider("flatness", v.flatness, a.flatness, c.flatness, b.flatness);
  consider("sustain", v.sustainRatio, a.sustainRatio, c.sustainRatio, b.sustain);
  return r;
}

struct Variant {
  std::vector<float> values;  // one per layout parameter
  AudioFeatures features;
  BoundsCheck check;          // against the source (or the morph endpoints' hull)
  bool within = false;
  std::string how;            // "vary 0.12", "inpaint", "breed", "morph 0.50"
  int renders = 0;            // renders spent finding it
};

// Renders `values` (all parameters) through the spec's script and measures the result.
inline AudioFeatures measurePreset(const MatchSpec& spec, const std::vector<float>& values) {
  std::vector<int> ids(values.size());
  for (size_t i = 0; i < ids.size(); ++i) ids[i] = static_cast<int>(i);
  return computeFeatures(renderWith(spec, ids, values), spec.sampleRate);
}

struct VaryOptions {
  int count = 8;
  double amount = 0.12;       // initial step (normalised units); shrinks by 0.75 after 3 rejections in a row
  double minAmount = 0.02;
  int maxRenders = 120;       // budget for the whole set
  uint64_t seed = 1;
  std::vector<bool> locked;   // empty: engine::defaultLocks
  FeatureBounds bounds;
  double minChange = 0.03;    // a variant must move some parameter at least this far (normalised)
};

// Mutations of `source` that stay within bounds of its measured sound.
inline std::vector<Variant> vary(const MatchSpec& spec, const engine::Layout& layout, const std::vector<float>& source,
                                 const VaryOptions& opt = {}) {
  const auto locked = opt.locked.empty() ? engine::defaultLocks(layout) : opt.locked;
  const AudioFeatures ref = measurePreset(spec, source);
  std::vector<Variant> out;
  double amount = opt.amount;
  int rejectsInRow = 0, renders = 1;
  for (uint64_t k = 0; renders < opt.maxRenders && int(out.size()) < opt.count; ++k) {
    Variant v;
    v.values = engine::mutate(layout, source, amount, opt.seed * 1000003ull + k, locked);
    if (engine::maxNormalizedChange(layout, source, v.values) < opt.minChange) continue;
    v.features = measurePreset(spec, v.values);
    ++renders;
    v.check = boundsRatio(ref, v.features, opt.bounds);
    v.within = v.check.ratio <= 1.0;
    char how[32];
    std::snprintf(how, sizeof how, "vary %.3f", amount);
    v.how = how;
    v.renders = renders;
    if (v.within) {
      out.push_back(v);
      rejectsInRow = 0;
    } else if (++rejectsInRow >= 3) {
      amount = std::max(opt.minAmount, amount * 0.75);
      rejectsInRow = 0;
    }
  }
  return out;
}

// Keeps the locked parameters and redraws the rest anywhere in range. A draw that sounds too different is
// pulled back along the straight line towards the source (normalised coordinates) to the farthest point
// still inside the bounds, found by bisection: the direction stays random, the distance is as large as the
// bounds allow, and the result is always inside (the source itself is at ratio 0). `steps` bisection steps
// (7 = 1/128 of the line).
inline Variant inpaint(const MatchSpec& spec, const engine::Layout& layout, const std::vector<float>& source,
                       const std::vector<bool>& locked, uint64_t seed, const FeatureBounds& bounds = {}, int steps = 7) {
  const AudioFeatures ref = measurePreset(spec, source);
  const auto draw = engine::resampleUnlocked(layout, source, locked, seed);
  Variant v;
  v.how = "inpaint";
  v.values = draw;
  v.features = measurePreset(spec, draw);
  v.check = boundsRatio(ref, v.features, bounds);
  v.renders = 2;
  if (v.check.ratio <= 1.0) { v.within = true; return v; }
  double lo = 0.0, hi = 1.0;  // fraction of the way from the source to the draw; lo is known to be inside
  Variant best;
  best.values = source;
  best.features = ref;
  best.check = {};
  for (int s = 0; s < steps; ++s) {
    const double mid = 0.5 * (lo + hi);
    Variant c;
    c.values = engine::morph(layout, source, draw, mid, locked);  // locked: untouched, bit for bit
    c.features = measurePreset(spec, c.values);
    c.check = boundsRatio(ref, c.features, bounds);
    ++v.renders;
    if (c.check.ratio <= 1.0) { lo = mid; best = c; } else hi = mid;
  }
  char how[48];
  std::snprintf(how, sizeof how, "inpaint %.2f of the draw", lo);
  best.how = how;
  best.within = true;
  best.renders = v.renders;
  return best;
}

// A morph point between a and b, measured against the hull of both endpoints' features.
inline Variant morphMeasured(const MatchSpec& spec, const engine::Layout& layout, const std::vector<float>& a, const std::vector<float>& b,
                             double t, const AudioFeatures& fa, const AudioFeatures& fb, const FeatureBounds& bounds = {}) {
  Variant v;
  char how[32];
  std::snprintf(how, sizeof how, "morph %.2f", t);
  v.how = how;
  v.values = engine::morph(layout, a, b, t, engine::defaultLocks(layout));
  v.features = measurePreset(spec, v.values);
  v.check = hullRatio(fa, fb, v.features, bounds);
  v.within = v.check.ratio <= 1.0;
  v.renders = 1;
  return v;
}

// A child of a and b (uniform crossover + small mutation), measured against the hull of both parents.
inline Variant breedMeasured(const MatchSpec& spec, const engine::Layout& layout, const std::vector<float>& a, const std::vector<float>& b,
                             uint64_t seed, const AudioFeatures& fa, const AudioFeatures& fb, const FeatureBounds& bounds = {}) {
  Variant v;
  v.how = "breed";
  v.values = engine::breed(layout, a, b, seed, 0.03, engine::defaultLocks(layout));
  v.features = measurePreset(spec, v.values);
  v.check = hullRatio(fa, fb, v.features, bounds);
  v.within = v.check.ratio <= 1.0;
  v.renders = 1;
  return v;
}

// The event script of a demo, for rendering presets: the notes only (its parameter automation would
// override the preset being measured).
inline MatchSpec presetSpec(const std::function<void(dsl::Patch&)>& build, const std::vector<engine::Event>& script,
                            double seconds, double sampleRate = 48000.0) {
  MatchSpec s;
  s.build = build;
  for (const auto& e : script) if (e.type != engine::Event::Type::Param) s.events.push_back(e);
  s.sampleRate = sampleRate;
  s.frames = static_cast<int>(seconds * sampleRate);
  return s;
}

}  // namespace tonic::analysis
