// tonic2_fxinfer: estimate an effects chain (tonic/analysis/fxinfer.hpp).
//
//   tonic2_fxinfer dry.wav wet.wav [--json out.json] [--evals N] [--restarts N] [--threads N]
//       estimate the chain that turns dry into wet (time-aligned; mono mix of each file is used)
//   tonic2_fxinfer --eval N [--first SEED] [--seconds S] [--evals N] [--restarts N] [--threads N]
//       synthetic evaluation: N random chains on held-out dry phrases, true vs estimated (Markdown)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "tonic/analysis/fxinfer.hpp"
#include "tonic/render/wav.hpp"

using namespace tonic;
using namespace tonic::analysis;

namespace {

std::string json(const FxChain& c, double distance, double dryDistance) {
  char b[1024];
  std::snprintf(b, sizeof b,
                "{\n  \"eq\": {\"lowBoostDb\": %.2f, \"airDb\": %.2f},\n  \"saturation\": {\"type\": \"%s\", \"drive\": %.3f},\n"
                "  \"compressor\": {\"type\": \"%s\", \"thresholdDb\": %.2f, \"amount\": %.3f},\n"
                "  \"echo\": {\"type\": \"%s\", \"time\": %.4f, \"feedback\": %.3f, \"mix\": %.3f},\n"
                "  \"space\": {\"type\": \"%s\", \"decay\": %.3f, \"mix\": %.3f},\n  \"distance\": %.5f,\n  \"dryDistance\": %.5f\n}\n",
                c.lowBoostDb, c.airDb, name(c.sat), c.drive, name(c.comp), c.thresholdDb, c.amount, name(c.echo), c.echoTime, c.feedback,
                c.echoMix, name(c.space), c.decay, c.spaceMix, distance, dryDistance);
  return b;
}

int evaluate(int count, unsigned first, double seconds, InferOptions opt) {
  const double sr = 48000.0;
  int satOk = 0, compOk = 0, echoOk = 0, spaceOk = 0;
  double eqErr = 0, echoTimeErr = 0;
  int echoTimeN = 0;
  std::printf("| # | true chain | estimated chain | dist (dry -> est) |\n|-|-|-|-|\n");
  for (int i = 0; i < count; ++i) {
    const unsigned seed = first + unsigned(i);
    const auto dry = dryPhrase(seed, seconds, sr);
    const FxChain truth = randomChain(seed);
    const auto wet = applyChain(truth, dry, sr);
    opt.seed = seed;
    const auto r = inferChain(dry, wet, sr, opt);
    const FxChain& e = r.chain;
    satOk += e.sat == truth.sat;
    compOk += e.comp == truth.comp;
    echoOk += e.echo == truth.echo || (e.echo != EchoType::None && truth.echo != EchoType::None);
    spaceOk += (e.space == SpaceType::None) == (truth.space == SpaceType::None);
    eqErr += std::fabs(e.lowBoostDb - truth.lowBoostDb) + std::fabs(e.airDb - truth.airDb);
    if (e.echo != EchoType::None && truth.echo != EchoType::None) { echoTimeErr += std::fabs(e.echoTime - truth.echoTime); ++echoTimeN; }
    std::printf("| %u | %s | %s | %.3f -> %.3f |\n", seed, describe(truth).c_str(), describe(e).c_str(), r.dryDistance, r.distance);
    std::fflush(stdout);
  }
  std::printf("\nSaturation type %d/%d, compressor type %d/%d, echo presence %d/%d, space presence %d/%d; "
              "mean EQ error %.2f dB per band; mean echo-time error %.1f ms.\n",
              satOk, count, compOk, count, echoOk, count, spaceOk, count, eqErr / (2.0 * count),
              echoTimeN ? 1000.0 * echoTimeErr / echoTimeN : 0.0);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  InferOptions opt;
  opt.threads = std::max(1, int(std::thread::hardware_concurrency()));
  int evalCount = 0;
  unsigned first = 1000;
  double seconds = 2.0;
  std::string jsonPath;
  std::vector<std::string> files;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--eval") evalCount = std::atoi(next().c_str());
    else if (a == "--first") first = unsigned(std::atoi(next().c_str()));
    else if (a == "--seconds") seconds = std::atof(next().c_str());
    else if (a == "--evals") opt.evalsPerFit = std::atoi(next().c_str());
    else if (a == "--restarts") opt.restarts = std::max(1, std::atoi(next().c_str()));
    else if (a == "--threads") opt.threads = std::max(1, std::atoi(next().c_str()));
    else if (a == "--json") jsonPath = next();
    else if (a == "--verbose") opt.log = [](const std::string& s) { std::fprintf(stderr, "%s\n", s.c_str()); };
    else if (!a.empty() && a[0] != '-') files.push_back(a);
    else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }
  if (evalCount > 0) return evaluate(evalCount, first, seconds, opt);
  if (files.size() != 2) {
    std::fprintf(stderr, "usage: %s dry.wav wet.wav [--json out.json] [--evals N] [--restarts N] [--threads N] [--verbose]\n"
                         "       %s --eval N [--first SEED] [--seconds S]\n", argv[0], argv[0]);
    return 2;
  }
  render::WavData d, w;
  if (!render::readWav(files[0], d) || !render::readWav(files[1], w) || d.channels.empty() || w.channels.empty()) {
    std::fprintf(stderr, "cannot read %s or %s (PCM 16/24/32 or float WAV)\n", files[0].c_str(), files[1].c_str());
    return 1;
  }
  if (d.sampleRate != w.sampleRate) { std::fprintf(stderr, "sample rates differ\n"); return 1; }
  const auto dry = monoMix(d.channels), wet = monoMix(w.channels);
  const auto r = inferChain(dry, wet, double(d.sampleRate), opt);
  const std::string out = json(r.chain, r.distance, r.dryDistance);
  std::printf("%s", out.c_str());
  if (!jsonPath.empty()) {
    if (FILE* f = std::fopen(jsonPath.c_str(), "w")) { std::fputs(out.c_str(), f); std::fclose(f); }
  }
  return 0;
}
