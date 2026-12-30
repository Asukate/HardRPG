#pragma once

#include "dom_shim.h"
#include <string>
#include <vector>
#include <functional>

// Interface between JS globals and host (or Vita) implementations.
// Implemented by both the host runtime (SDL2) and the Vita runtime.

struct stb_vorbis;

class WavReader;
class WakeFile;   // wake_file.h

namespace host {

// Filesystem: returns nullptr on failure. Caller frees with freeFile.
struct FileData {
    uint8_t *data;
    size_t size;
};
FileData *readFile(const std::string &path);
void freeFile(FileData *f);
// The game has a hardrpg.pak that is in use. Everything about packed games asks this first.
bool packedGame();
// What a player should know first when this packed game stopped with an error, or "".
std::string packedAdvice();
// Part of a file inside hardrpg.pak: 1 read, 0 failed, -1 not in the container
// (the caller reads the file itself).
int readPackedPart(const std::string &path, size_t offset, size_t size, void *to);
bool fileExists(const std::string &path);
bool mkdirs(const std::string &path);
// A folder, with all that is in it when recursive. The folders a game is made of (img, data ...)
// stay, and it is told that they are gone: some games delete themselves when a file was changed.
bool removeFolder(const std::string &path, bool recursive);
bool writeFile(const std::string &path, const uint8_t *data, size_t size);
bool removeFile(const std::string &path);
// Commit a freshly named file by filesystem rename; destination must be absent.
bool renameFreshFile(const std::string &source, const std::string &destination);
std::vector<std::string> listDir(const std::string &path);
bool appendFile(const std::string &path, const uint8_t *data, size_t size);

// Path metadata for the JS-side statSync().
struct StatInfo {
    bool exists;
    bool isDir;
    long long size;
};
StatInfo statPath(const std::string &path);


// Resolve a game-relative URL/path to the platform filesystem path. This is
// also used by native subsystems such as SceAvPlayer that open files directly.
std::string resolvePath(const std::string &path);

// For a file that is read bit by bit while it plays, also one inside hardrpg.pak: a new WakeFile, or null.
WakeFile *openWakeFile(const std::string &path);

// Push a runtime-discovered 32-hex-char RPG Maker encryption key (for games
// whose System.json is itself encrypted, e.g. OMORI's System.KEL).
void setEncryptionKeyHex(const char *hex32);

// Capture paths and the current key on the JS thread. Only open() runs
// on a worker. Decoder and its backing store move together on admission.
struct VorbisOpen {
    VorbisOpen() = default;
    VorbisOpen(const VorbisOpen &) = delete;
    VorbisOpen &operator=(const VorbisOpen &) = delete;
    ~VorbisOpen();
    bool capture(const std::string &url);
    void open(size_t maxMemoryBytes);
    std::string full;
    bool encrypted = false;
    uint8_t key[16] = {};
    std::vector<uint8_t> memory;
    size_t sourceBytes = 0;
    stb_vorbis *decoder = nullptr;
    WavReader *wav = nullptr;   // WAV data under a Vorbis name
    bool ready() const { return decoder || wav; }
};

// Seekable source using bounded reads of the game file. The decoder owns its reader.
stb_vorbis *openVorbisStream(const std::string &path, size_t sourceBytes);
// The same for a track that is really PCM WAV; null for anything else.
WavReader *openWavStream(const std::string &path, size_t sourceBytes);

// Prepare a file-backed Vorbis source without materializing the entire asset in
// RAM. Plain .ogg returns its resolved path. Encrypted RPG Maker .rpgmvo/.ogg_ is
// copied/decrypted incrementally into a deterministic cache file and that path
// is returned. MZ uses the key in the current game's data/System.json.
// The cache contains only the user's imported game data.
bool prepareVorbisStreamFile(const std::string &path, std::string *outPath,
                             size_t *outSourceBytes = nullptr);

// If the Vorbis source is at most `maxBytes` compressed bytes, read and
// decrypt it directly into memory (no disk cache write and zero SD seeks
// during playback/looping). Returns true only when the source fit within
// `maxBytes` and was successfully loaded into `*outBytes`.
bool readVorbisStreamMemory(const std::string &path, size_t maxBytes,
                            std::vector<uint8_t> *outBytes,
                            size_t *outSourceBytes = nullptr);

// Synchronous XHR: returns raw bytes of URL (already decrypted for .rpgmv*).
// status 200 on success, 404 if missing.
struct XhrResult {
    int status;
    uint8_t *data;
    size_t size;
};
XhrResult *xhrGet(const std::string &url);
void freeXhr(XhrResult *r);

// Decode an image into straight RGBA8888. Returns 1 on success and 0 on failure.
// w/h output the source dimensions.
int decodeImage(const uint8_t *data, size_t size, int *outW, int *outH,
                uint8_t **outPixels);
// Why the last decodeImage failed ("outofmem", "bad png", ...), or "".
const char *lastDecodeFailure();
// Frees pixels returned by decodeImage (they are not always from malloc).
void freeImage(uint8_t *pixels);
// Decode PNG or WebP directly into a w*h*4 byte buffer supplied by `alloc`.
// The caller owns that buffer even if decoding fails after allocation.
// Returns 1 on success, 0 on failure, -1 for a different image format.
int decodeImageInto(const uint8_t *data, size_t size, int *outW, int *outH,
                    uint8_t *(*alloc)(void *ctx, int w, int h), void *ctx);
// PNG decode delivered in strips of `stripRows` rows (straight RGBA) through
// a small buffer. `begin` sees the size first and returns 0 to decline.
// Returns 1 on success, 0 on failure after begin accepted, -1 not a PNG,
// -2 declined (by begin, or an interlaced PNG, which needs the whole image).
int decodePngStrips(const uint8_t *data, size_t size, int stripRows,
                    int (*begin)(void *ctx, int w, int h),
                    int (*rows)(void *ctx, int y, int n, uint8_t *rgba),
                    void *ctx);
// The same for a WebP too. Slower when memory is short: libwebp decodes the
// file once per part that fits.
int decodePictureStrips(const uint8_t *data, size_t size, int stripRows,
                        int (*begin)(void *ctx, int w, int h),
                        int (*rows)(void *ctx, int y, int n, uint8_t *rgba),
                        void *ctx);
bool webpSize(const uint8_t *data, size_t size, int *w, int *h);

// Audio decode: decodes ogg vorbis into PCM (float32 mono/stereo, sampleRate).
// Returns sample count, or 0 on failure. Caller frees outPcm.
int decodeAudio(const uint8_t *data, size_t size, float **outPcm,
                int *outChannels, int *outSampleRate);

// Platform loop: called once per frame.
void pumpFrame();

} // namespace host
