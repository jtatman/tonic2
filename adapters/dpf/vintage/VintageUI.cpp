// Tonic Vintage UI: the generic macro surface over the vintage demo's parameters.
#include "../TonicDpfUI.hpp"
#include "demo_synths.hpp"

START_NAMESPACE_DISTRHO

UI* createUI() { return new TonicDpfUI(demos::vintagePoly, "TONIC VINTAGE"); }

END_NAMESPACE_DISTRHO
