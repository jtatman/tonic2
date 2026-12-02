// Tonic Strip UI: the generic surface over the channel strip's parameters.
#include "../TonicDpfUI.hpp"
#include "demo_synths.hpp"

START_NAMESPACE_DISTRHO

UI* createUI() { return new TonicDpfUI(demos::consoleStrip, "TONIC STRIP"); }

END_NAMESPACE_DISTRHO
