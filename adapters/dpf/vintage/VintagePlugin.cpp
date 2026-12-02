// Tonic Vintage: the M12 vintage polysynth (character blocks only) as a plugin.
#include "../TonicDpfPlugin.hpp"
#include "demo_synths.hpp"

START_NAMESPACE_DISTRHO

Plugin* createPlugin() {
  return new TonicDpfPlugin(demos::vintagePoly,
                            {"TonicVintage",
                             "Vintage polysynth built from tonic2's character blocks: OTA filter, triode drive, BBD chorus, "
                             "spring reverb and a console channel strip.",
                             "tonic2", "https://github.com/jtatman/tonic2", "Unlicense", d_version(0, 2, 0),
                             d_cconst('T', 'n', 'V', 'n')});
}

END_NAMESPACE_DISTRHO
