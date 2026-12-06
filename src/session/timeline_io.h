#pragma once
// Moves an arrangement between a Session and the interchange model (io/interchange.h): reading the clips of a track out as an EditTrack,
// and placing an imported timeline into the session as new tracks. The caller makes sure the audio device is stopped (tracks are added).
#include <string>
#include <vector>

#include "io/interchange.h"
#include "session/session.h"

namespace wezt::session {

io::EditTrack editTrackOf(Session& s, TrackId id);

// Finds a media file: by path, then by file name in `dirs` (searched recursively, up to 20000 entries each). Empty when not found.
std::string resolveMedia(const std::vector<std::string>& dirs, const std::string& file, const std::string& name);

struct PlaceResult { std::vector<TrackId> made; int clips = 0, offline = 0; };
// One new track per EditTrack. Media that cannot be found or loaded becomes a silent offline clip that keeps its name and place.
PlaceResult placeTimeline(Session& s, const io::EditTimeline& tl, const std::vector<std::string>& searchDirs);

}  // namespace wezt::session
