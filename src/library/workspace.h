#pragma once
// Workspace: the audio files in the places you work from (your sound folders, partner folders, this project's audio folder), listed with what is
// in their headers, searchable and sortable, so you can find a file by its length, sample rate or channels before you put it on a track.
//
// Header information is read from WAV and AIFF files without decoding them; other formats (MP3) are listed with their name and size only.
#include <cstdint>
#include <string>
#include <vector>

namespace wezt::library {

struct WsEntry {
  std::string path, name, ext;     // name is the file name without its extension, ext is lower case with the dot
  std::uintmax_t bytes = 0;
  bool known = false;              // false when the header could not be read (MP3 and others)
  double seconds = 0.0, rate = 0.0;
  int channels = 0, bits = 0;
  bool floating = false;
};

// Reads the header of a WAV (PCM, float, extensible) or AIFF file. Returns false for other or damaged files.
bool readAudioInfo(const std::string& path, WsEntry& out);

// Every .wav .aiff .aif .mp3 file below `dirs` (up to `maxDepth` levels, `maxFiles` files in all), each folder listed once even if given twice.
std::vector<WsEntry> scanWorkspace(const std::vector<std::string>& dirs, std::size_t maxFiles = 20000, int maxDepth = 6);

enum class WsSort { Name, Length, Size, Rate, Channels };
void sortWorkspace(std::vector<WsEntry>& v, WsSort by, bool ascending);

// Words in `query` must all match (case-insensitive, in the name or the folder). Tokens with a comparison filter by the header:
//   len>2  len<0.5   (seconds)   rate=48000   ch=2   mono   stereo
std::vector<WsEntry> filterWorkspace(const std::vector<WsEntry>& v, const std::string& query);

std::string formatDuration(double seconds);   // "1:02.5", "0.37 s"

}  // namespace wezt::library
