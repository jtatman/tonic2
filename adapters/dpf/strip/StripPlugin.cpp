// Tonic Strip: the console channel strip (examples/demo_synths.hpp consoleStrip) as an insert effect.
#include "../TonicDpfPlugin.hpp"
#include "demo_synths.hpp"

START_NAMESPACE_DISTRHO

Plugin* createPlugin() {
  return new TonicDpfPlugin(demos::consoleStrip,
                            {"TonicStrip",
                             "Console channel strip from tonic2's character blocks: transformer, passive EQ, opto / FET / "
                             "VCA / vari-mu compressor, tape.",
                             "tonic2", "https://github.com/jtatman/tonic2", "Unlicense", d_version(0, 2, 0),
                             d_cconst('T', 'n', 'S', 't')});
}

END_NAMESPACE_DISTRHO
