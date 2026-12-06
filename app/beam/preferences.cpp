#include "beam/preferences.h"

#include "settings/streamingpreferences.h"

namespace BeamPreferences
{

void applyFixed(StreamingPreferences* preferences)
{
    // No mDNS. Through the tunnel every host is 127.0.0.1, and mDNS only reaches the local network,
    // so nothing it finds can be the peer -- but it does find this PC's own Sunshine, which every
    // Beam install runs for hosting, and adds it under its real LAN address. Upstream's default is
    // on, so reading defaults alone would have turned it on.
    preferences->enableMdns = false;

    // The renderer stays Auto: on Windows that is D3D11, falling back to Vulkan by itself when D3D11
    // cannot decode the stream. The choice is read on macOS alone, so offering it would change
    // nothing on Windows.
    preferences->rendererSelection = StreamingPreferences::RS_AUTO;
}

}
