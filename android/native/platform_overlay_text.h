#pragma once

#include <string>

namespace osd {
std::string overlay_text();
}
namespace song_osd {
std::string overlay_text();
bool controls_available(bool stepping);
}
namespace challenge_osd {
std::string overlay_text();
}
namespace cockpit_osd {
std::string overlay_text();
}
namespace frame_monitor {
std::string overlay_text(double refreshHz);
void reset_samples();
}
