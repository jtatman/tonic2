// DPF metadata for the Tonic Vintage plugin (the "vintage" demo synth from examples/demo_synths.hpp, M12).
#pragma once

#define DISTRHO_PLUGIN_BRAND   "tonic2"
#define DISTRHO_PLUGIN_NAME    "Tonic Vintage"
#define DISTRHO_PLUGIN_URI     "https://github.com/jtatman/tonic2#vintage"
#define DISTRHO_PLUGIN_CLAP_ID "io.github.jtatman.tonic2.vintage"

#define DISTRHO_PLUGIN_BRAND_ID  Tnc2
#define DISTRHO_PLUGIN_UNIQUE_ID TnVn

// The build sets TONIC2_HAS_UI=0 when the UI is disabled (e.g. headless Linux without X11/GL headers).
#ifndef TONIC2_HAS_UI
#define TONIC2_HAS_UI 1
#endif
#define DISTRHO_PLUGIN_HAS_UI          TONIC2_HAS_UI
#define DISTRHO_UI_USE_NANOVG          1
#define DISTRHO_UI_FILE_BROWSER        TONIC2_HAS_UI  // preset LOAD / SAVE buttons (CMake: USE_FILE_BROWSER)
#define DISTRHO_UI_USER_RESIZABLE      0
#define DISTRHO_UI_DEFAULT_WIDTH       720
#define DISTRHO_UI_DEFAULT_HEIGHT      380
#define DISTRHO_PLUGIN_IS_RT_SAFE      1
#define DISTRHO_PLUGIN_IS_SYNTH        1
#define DISTRHO_PLUGIN_NUM_INPUTS      0
#define DISTRHO_PLUGIN_NUM_OUTPUTS     2
#define DISTRHO_PLUGIN_WANT_MIDI_INPUT 1
#define DISTRHO_PLUGIN_WANT_LATENCY    1  // patch latency reported on activate()
#define DISTRHO_PLUGIN_WANT_STATE      1  // ccmap (saved with the project) + learn command
#define DISTRHO_PLUGIN_WANT_FULL_STATE 1
#define DISTRHO_PLUGIN_WANT_DIRECT_ACCESS 1  // UI reads live learn status and bindings when in-process
#define DISTRHO_PLUGIN_LV2_CATEGORY    "lv2:InstrumentPlugin"
#define DISTRHO_PLUGIN_VST3_CATEGORIES "Instrument|Synth"
#define DISTRHO_PLUGIN_CLAP_FEATURES   "instrument", "synthesizer", "stereo"
