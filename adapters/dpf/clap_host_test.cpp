// Minimal CLAP host used as a test: loads a built .clap, checks the descriptor and parameters, sends a
// chord as CLAP note events plus a parameter change, renders 2 s and checks the audio.
// Usage: tonic2_clap_host_test path/to/plugin.clap [out.wav]
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "entry.h"
#include "events.h"
#include "ext/latency.h"
#include "ext/params.h"
#include "ext/state.h"
#include "host.h"
#include "plugin-factory.h"
#include "plugin.h"
#include "process.h"
#include "tonic/render/wav.hpp"

namespace {

int failures = 0;
void check(bool ok, const std::string& name, const std::string& detail) {
  std::printf("[%s] %s  (%s)\n", ok ? "PASS" : "FAIL", name.c_str(), detail.c_str());
  if (!ok) ++failures;
}

const void* hostGetExtension(const clap_host_t*, const char*) { return nullptr; }
void hostNoop(const clap_host_t*) {}

// Input event list over a fixed array of events (one block's worth).
struct EventList {
  std::vector<const clap_event_header_t*> events;
  static uint32_t size(const clap_input_events_t* l) {
    return static_cast<uint32_t>(static_cast<const EventList*>(l->ctx)->events.size());
  }
  static const clap_event_header_t* get(const clap_input_events_t* l, uint32_t i) {
    return static_cast<const EventList*>(l->ctx)->events[i];
  }
};
bool tryPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }

clap_event_note_t note(uint16_t type, uint32_t time, int16_t key, double velocity) {
  clap_event_note_t e{};
  e.header.size = sizeof(e);
  e.header.time = time;
  e.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
  e.header.type = type;
  e.note_id = -1;
  e.port_index = 0;
  e.channel = 0;
  e.key = key;
  e.velocity = velocity;
  return e;
}

// Probe plugin: output == "level". Checks where a MIDI CC (sample-accurate) and a parameter automation
// event (block-accurate under DPF) take effect.
void runProbe(const clap_plugin_t* plugin, const clap_param_info_t& level) {
  constexpr uint32_t block = 256;
  std::vector<float> l(block), r(block);
  float* chans[2] = {l.data(), r.data()};
  clap_audio_buffer_t audioOut{};
  audioOut.data32 = chans;
  audioOut.channel_count = 2;
  std::vector<float> out;
  for (int b = 0; b < 6; ++b) {
    EventList list;
    clap_event_midi_t midi{};
    clap_event_param_value_t pv{};
    if (b == 2) {  // CC 1 = 127 at frame 100
      midi.header = {sizeof(midi), 100, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
      midi.port_index = 0;
      midi.data[0] = 0xB0;
      midi.data[1] = 1;
      midi.data[2] = 127;
      list.events.push_back(&midi.header);
    }
    if (b == 4) {  // automation to 0.25 at frame 50
      pv.header = {sizeof(pv), 50, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
      pv.param_id = level.id;
      pv.note_id = -1;
      pv.port_index = -1;
      pv.channel = -1;
      pv.key = -1;
      pv.value = 0.25;
      list.events.push_back(&pv.header);
    }
    clap_input_events_t in{&list, EventList::size, EventList::get};
    clap_output_events_t outEv{nullptr, tryPush};
    clap_process_t proc{};
    proc.steady_time = static_cast<int64_t>(b) * block;
    proc.frames_count = block;
    proc.audio_outputs = &audioOut;
    proc.audio_outputs_count = 1;
    proc.in_events = &in;
    proc.out_events = &outEv;
    plugin->process(plugin, &proc);
    out.insert(out.end(), l.begin(), l.end());
  }
  const size_t cc = 2 * block + 100, au = 4 * block;
  check(out[cc - 1] == 0.f && out[cc] == 1.f, "MIDI CC lands on its exact frame (sample-accurate)",
        std::to_string(out[cc - 1]) + " -> " + std::to_string(out[cc]));
  check(out[au - 1] == 1.f && out[au] == 0.25f && out[au + 49] == 0.25f,
        "automation applies from the start of its host block (DPF: block-accurate)",
        std::to_string(out[au - 1]) + " -> " + std::to_string(out[au]));

  // CC bindings persist in plugin state: save, rebind CC 1 -> CC 20 in the saved text, load, verify.
  auto* state = static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
  std::string saved;
  clap_ostream_t os{&saved, [](const clap_ostream_t* s, const void* buf, uint64_t n) -> int64_t {
                      static_cast<std::string*>(s->ctx)->append(static_cast<const char*>(buf), n);
                      return static_cast<int64_t>(n);
                    }};
  const bool savedOk = state && state->save(plugin, &os);
  const size_t at = saved.find("1=0");
  check(savedOk && at != std::string::npos, "saved state contains the CC map (CC 1 -> level)", std::to_string(saved.size()) + " bytes");
  if (!savedOk || at == std::string::npos) return;
  std::string edited = saved;
  edited.replace(at, 3, "20=0");
  struct Reader { const std::string* s; size_t pos; } rd{&edited, 0};
  clap_istream_t is{&rd, [](const clap_istream_t* s, void* buf, uint64_t n) -> int64_t {
                      auto* r = static_cast<Reader*>(s->ctx);
                      const size_t k = std::min<size_t>(static_cast<size_t>(n), r->s->size() - r->pos);
                      std::memcpy(buf, r->s->data() + r->pos, k);
                      r->pos += k;
                      return static_cast<int64_t>(k);
                    }};
  check(state->load(plugin, &is), "load edited state", "ok");
  EventList list;
  clap_event_midi_t cc20{}, cc1{};
  cc20.header = {sizeof(cc20), 10, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
  cc20.data[0] = 0xB0; cc20.data[1] = 20; cc20.data[2] = 127;
  cc1.header = {sizeof(cc1), 50, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
  cc1.data[0] = 0xB0; cc1.data[1] = 1; cc1.data[2] = 0;
  list.events = {&cc20.header, &cc1.header};
  clap_input_events_t in{&list, EventList::size, EventList::get};
  clap_output_events_t outEv{nullptr, tryPush};
  clap_process_t proc{};
  proc.frames_count = block;
  proc.audio_outputs = &audioOut;
  proc.audio_outputs_count = 1;
  proc.in_events = &in;
  proc.out_events = &outEv;
  plugin->process(plugin, &proc);
  check(l[9] == 0.25f && l[10] == 1.f && l[200] == 1.f, "after load: CC 20 drives level, CC 1 no longer does",
        std::to_string(l[9]) + " -> " + std::to_string(l[10]) + ", " + std::to_string(l[200]));
}

}  // namespace

// The plugin reports its patch latency (CompiledGraph::latency) through the CLAP latency extension.
// Poly and probe have no lookahead or oversampling (0 frames); vintage's tape stage runs at 2x (31 frames).
int g_expectedLatency = 0;
bool g_vintage = false;
bool g_strip = false;  // effect: fed a tone on its audio input instead of notes
void checkLatency(const clap_plugin_t* plugin) {
  auto* lat = static_cast<const clap_plugin_latency_t*>(plugin->get_extension(plugin, CLAP_EXT_LATENCY));
  check(lat != nullptr && int(lat->get(plugin)) == g_expectedLatency, "latency extension reports the patch latency",
        lat ? std::to_string(lat->get(plugin)) + " frames" : "no latency extension");
}

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: %s plugin.clap [out.wav]\n", argv[0]); return 2; }
  const char* path = argv[1];
#if defined(_WIN32)
  HMODULE lib = LoadLibraryA(path);
  auto* entry = lib ? reinterpret_cast<const clap_plugin_entry_t*>(GetProcAddress(lib, "clap_entry")) : nullptr;
#else
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) std::fprintf(stderr, "dlopen: %s\n", dlerror());
  auto* entry = lib ? static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry")) : nullptr;
#endif
  check(entry != nullptr, "load plugin and find clap_entry", path);
  if (!entry) return 1;
  check(entry->init(path), "entry init", "ok");
  auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
  const uint32_t count = factory ? factory->get_plugin_count(factory) : 0;
  check(count == 1, "factory has one plugin", std::to_string(count));
  if (count != 1) return 1;
  const clap_plugin_descriptor_t* desc = factory->get_plugin_descriptor(factory, 0);
  const bool probe = std::string(desc->id) == "io.github.jtatman.tonic2.probe";
  const bool vintage = std::string(desc->id) == "io.github.jtatman.tonic2.vintage";
  if (vintage) { g_expectedLatency = 31; g_vintage = true; }
  g_strip = std::string(desc->id) == "io.github.jtatman.tonic2.strip";
  if (g_strip) g_expectedLatency = 31;  // tape stage at 2x
  check(probe || vintage || g_strip || std::string(desc->id) == "io.github.jtatman.tonic2.poly", "descriptor id", desc->id);

  clap_host_t host{CLAP_VERSION, nullptr, "tonic2 test host", "tonic2", "", "0.1",
                   hostGetExtension, hostNoop, hostNoop, hostNoop};
  const clap_plugin_t* plugin = factory->create_plugin(factory, &host, desc->id);
  check(plugin && plugin->init(plugin), "create + init plugin", "ok");
  if (!plugin) return 1;

  auto* params = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
  const uint32_t nParams = params ? params->count(plugin) : 0;
  clap_param_info_t cutoff{};
  bool haveCutoff = false;
  for (uint32_t i = 0; i < nParams; ++i) {
    clap_param_info_t info{};
    if (params->get_info(plugin, i, &info) && std::string(info.name) == (probe ? "level" : g_strip ? "threshold" : "cutoff")) {
      cutoff = info;
      haveCutoff = true;
    }
  }
  if (probe) {
    check(haveCutoff, "probe: parameter 'level' exposed", std::to_string(nParams) + " param(s)");
    check(plugin->activate(plugin, 48000.0, 1, 256) && plugin->start_processing(plugin), "activate + start", "48 kHz");
    checkLatency(plugin);
    runProbe(plugin, cutoff);
    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
    entry->deinit();
#if defined(_WIN32)
    FreeLibrary(lib);
#else
    dlclose(lib);
#endif
    std::printf("\n%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
  }
  const double cMin = g_strip ? -40.0 : g_vintage ? 80.0 : 100.0, cMax = g_strip ? 0.0 : g_vintage ? 12000.0 : 8000.0,
               cDef = g_strip ? -18.0 : g_vintage ? 1200.0 : 900.0, cSet = g_strip ? -24.0 : 3000.0;
  check(haveCutoff && cutoff.min_value == cMin && cutoff.max_value == cMax && cutoff.default_value == cDef,
        std::string("parameter '") + (g_strip ? "threshold" : "cutoff") + "' exposed with range and default",
        std::to_string(nParams) + " param(s)");

  const double sr = 48000.0;
  const uint32_t block = 256;
  check(plugin->activate(plugin, sr, 1, block) && plugin->start_processing(plugin), "activate + start", "48 kHz");
  checkLatency(plugin);

  const int blocks = static_cast<int>(2.0 * sr / block);
  std::vector<std::vector<float>> out(2, std::vector<float>(static_cast<size_t>(blocks) * block));
  std::vector<float> l(block), r(block);
  float* chans[2] = {l.data(), r.data()};
  clap_audio_buffer_t audioOut{};
  audioOut.data32 = chans;
  audioOut.channel_count = 2;
  // Effect input: a 220 Hz tone from frame 10 (so the first frames stay silent, as for the synths).
  std::vector<float> il(block), ir(block);
  float* inChans[2] = {il.data(), ir.data()};
  clap_audio_buffer_t audioIn{};
  audioIn.data32 = inChans;
  audioIn.channel_count = 2;

  const int16_t chord[3] = {57, 60, 64};
  for (int b = 0; b < blocks; ++b) {
    std::vector<clap_event_note_t> notes;
    clap_event_param_value_t pv{};
    EventList list;
    if (b == 0) for (int16_t k : chord) notes.push_back(note(CLAP_EVENT_NOTE_ON, 10, k, 0.8));
    if (b == blocks / 2) for (int16_t k : chord) notes.push_back(note(CLAP_EVENT_NOTE_OFF, 0, k, 0.0));
    for (auto& n : notes) list.events.push_back(&n.header);
    if (b == 20) {
      pv.header.size = sizeof(pv);
      pv.header.time = 0;
      pv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      pv.header.type = CLAP_EVENT_PARAM_VALUE;
      pv.param_id = cutoff.id;
      pv.note_id = -1;
      pv.port_index = -1;
      pv.channel = -1;
      pv.key = -1;
      pv.value = cSet;
      list.events.push_back(&pv.header);
    }
    clap_input_events_t in{&list, EventList::size, EventList::get};
    clap_output_events_t outEv{nullptr, tryPush};
    clap_process_t proc{};
    proc.steady_time = static_cast<int64_t>(b) * block;
    proc.frames_count = block;
    proc.audio_outputs = &audioOut;
    proc.audio_outputs_count = 1;
    if (g_strip) {
      for (uint32_t i = 0; i < block; ++i) {
        const int64_t f = static_cast<int64_t>(b) * block + i;
        il[i] = ir[i] = f < 10 ? 0.f : 0.3f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 220.0 * double(f) / sr));
      }
      proc.audio_inputs = &audioIn;
      proc.audio_inputs_count = 1;
    }
    proc.in_events = &in;
    proc.out_events = &outEv;
    plugin->process(plugin, &proc);
    for (uint32_t i = 0; i < block; ++i) {
      out[0][static_cast<size_t>(b) * block + i] = l[i];
      out[1][static_cast<size_t>(b) * block + i] = r[i];
    }
  }

  double value = 0;
  const bool got = params && params->get_value(plugin, cutoff.id, &value);
  check(got && value == cSet, "parameter change event reaches the plugin", std::to_string(value));

  double peak = 0, sum = 0;
  bool finite = true;
  for (const auto& c : out)
    for (float v : c) { finite &= std::isfinite(v); peak = std::max(peak, double(std::fabs(v))); sum += double(v) * v; }
  const double rms = std::sqrt(sum / (2.0 * out[0].size()));
  check(finite && peak > 0.01 && peak < 1.0 && rms > 1e-3, g_strip ? "processes a tone on its audio input" : "renders a chord through the plugin",
        "peak " + std::to_string(peak) + ", rms " + std::to_string(rms));
  // The first block before the note (frames < 10) must be silent: notes are sample-accurate.
  check(out[0][0] == 0.f && out[0][5] == 0.f, "silent before the first note-on frame", "ok");
  if (argc > 2) tonic::render::writeWavFloat(argv[2], out, static_cast<int>(sr));

  plugin->stop_processing(plugin);
  plugin->deactivate(plugin);
  plugin->destroy(plugin);
  entry->deinit();
#if defined(_WIN32)
  FreeLibrary(lib);
#else
  dlclose(lib);
#endif
  std::printf("\n%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
