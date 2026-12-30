#pragma once

#include "vorbis_reader.h"
#include <memory>
#include <new>

// PCM WAV track, read a block at a time from a game file or from memory.
// Browsers decode audio by content, so games ship WAV data under .ogg and
// .rpgmvo names. Output is always 16-bit stereo at the file's own rate.
class WavReader {
public:
    // Takes ownership of the source. Returns null when it is not PCM WAV.
    static WavReader *open(std::unique_ptr<VorbisReader> file, uint32_t bytes) {
        std::unique_ptr<WavReader> wav(new (std::nothrow) WavReader());
        if (!wav || !file) return nullptr;
        wav->file_ = std::move(file);
        wav->length_ = bytes;
        return wav->parse() ? wav.release() : nullptr;
    }
    // `data` must outlive the reader.
    static WavReader *openMemory(const uint8_t *data, size_t bytes) {
        if (!isWav(data, bytes) || bytes > 0x7fffffffu) return nullptr;
        std::unique_ptr<WavReader> wav(new (std::nothrow) WavReader());
        if (!wav) return nullptr;
        wav->data_ = data;
        wav->length_ = (uint32_t)bytes;
        return wav->parse() ? wav.release() : nullptr;
    }
    static bool isWav(const uint8_t *data, size_t bytes) {
        return data && bytes >= 12 && !std::memcmp(data, "RIFF", 4) &&
               !std::memcmp(data + 8, "WAVE", 4);
    }

    uint32_t sampleRate() const { return rate_; }
    uint64_t frames() const { return frames_; }

    bool seek(uint64_t frame) {
        if (frame > frames_) return false;
        frame_ = (uint32_t)frame;
        return true;
    }

    int read(int16_t *out, uint32_t want) {
        uint8_t block[4096];
        const uint32_t perBlock = sizeof(block) / align_;
        uint32_t done = 0;
        while (done < want && frame_ < frames_) {
            const uint32_t n = std::min({want - done, perBlock, frames_ - frame_});
            if (!bytes(start_ + frame_ * align_, block, n * align_)) break;
            const uint32_t width = bits_ / 8;
            for (uint32_t i = 0; i < n; ++i) {
                const uint8_t *p = block + i * align_;
                const int16_t left = sample(p);
                *out++ = left;
                *out++ = channels_ > 1 ? sample(p + width) : left;
            }
            frame_ += n;
            done += n;
        }
        return (int)done;
    }

private:
    static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
    static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

    int16_t sample(const uint8_t *p) const {
        if (float_) {
            float f;
            std::memcpy(&f, p, 4);
            if (!(f > -1.0f)) return -32768;   // also NaN
            return f >= 1.0f ? 32767 : (int16_t)(f * 32767.0f);
        }
        if (bits_ == 8) return (int16_t)((p[0] - 128) * 256);
        return (int16_t)le16(p + bits_ / 8 - 2);   // the top 16 bits
    }

    bool bytes(uint32_t at, uint8_t *dst, uint32_t n) {
        if (at > length_ || n > length_ - at) return false;
        if (file_) return file_->seek(at) && file_->read(dst, (int)n);
        std::memcpy(dst, data_ + at, n);
        return true;
    }

    bool parse() {
        uint8_t b[40];
        if (!bytes(0, b, 12) || !isWav(b, 12)) return false;
        for (uint64_t at = 12; at + 8 <= length_;) {
            if (!bytes((uint32_t)at, b, 8)) return false;
            const uint32_t size = le32(b + 4);
            const bool format = !std::memcmp(b, "fmt ", 4);
            const bool data = !std::memcmp(b, "data", 4);
            at += 8;
            if (format) {
                const uint32_t n = std::min<uint32_t>(size, sizeof(b));
                if (n < 16 || !bytes((uint32_t)at, b, n)) return false;
                uint32_t kind = le16(b);
                if (kind == 0xfffe && n >= 26) kind = le16(b + 24);   // extensible
                channels_ = le16(b + 2);
                rate_ = le32(b + 4);
                align_ = le16(b + 12);
                bits_ = le16(b + 14);
                float_ = kind == 3;
                if (float_ ? bits_ != 32
                           : kind != 1 || (bits_ != 8 && bits_ != 16 &&
                                           bits_ != 24 && bits_ != 32)) return false;
                if (!rate_ || channels_ < 1 || channels_ > 8 ||
                    align_ != channels_ * bits_ / 8) return false;
            } else if (data) {
                if (!align_) return false;
                start_ = (uint32_t)at;
                // A cut-off file, or a streamed one with no real size, plays
                // as far as it goes.
                frames_ = std::min(size, length_ - start_) / align_;
                return frames_ > 0;
            }
            at += (uint64_t)size + (size & 1);
        }
        return false;
    }

    std::unique_ptr<VorbisReader> file_;
    const uint8_t *data_ = nullptr;
    uint32_t length_ = 0, start_ = 0, rate_ = 0, align_ = 0, frames_ = 0, frame_ = 0;
    uint32_t channels_ = 0, bits_ = 0;
    bool float_ = false;
};
