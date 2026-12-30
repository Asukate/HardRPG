#pragma once

#include "dr_mp3.h"
#include "wake_file.h"
#include <memory>
#include <new>

// A long MP3 track, decoded from the card while it plays.
namespace mp3_file {

struct Source {
    std::unique_ptr<WakeFile> file;
    uint64_t at = 0;
};
inline size_t read(void *user, void *to, size_t n) {
    Source *s = static_cast<Source *>(user);
    const size_t got = s->file->readAt(to, n, s->at);
    s->at += got;
    return got;
}
inline drmp3_bool32 seek(void *user, int offset, drmp3_seek_origin origin) {
    Source *s = static_cast<Source *>(user);
    const int64_t base = origin == DRMP3_SEEK_SET ? 0 : origin == DRMP3_SEEK_CUR ? (int64_t)s->at : (int64_t)s->file->size();
    if (base + offset < 0) return DRMP3_FALSE;
    s->at = (uint64_t)(base + offset);
    return DRMP3_TRUE;
}
inline drmp3_bool32 tell(void *user, drmp3_int64 *at) {
    *at = (drmp3_int64) static_cast<Source *>(user)->at;
    return DRMP3_TRUE;
}

// For any decoder made with new, from here or from memory.
inline void close(drmp3 *mp3) {
    if (!mp3) return;
    Source *source = mp3->onRead == read ? static_cast<Source *>(mp3->pUserData) : nullptr;
    drmp3_uninit(mp3);
    delete mp3;
    delete source;
}
inline drmp3 *open(std::unique_ptr<WakeFile> file) {
    if (!file) return nullptr;
    Source *source = new (std::nothrow) Source();
    if (source) source->file = std::move(file);
    drmp3 *mp3 = new (std::nothrow) drmp3{};
    if (source && mp3 && drmp3_init(mp3, read, seek, tell, nullptr, source, nullptr))
        return mp3;
    delete mp3;
    delete source;
    return nullptr;
}
inline drmp3 *open(const std::string &path) {
    std::unique_ptr<WakeFile> file(new (std::nothrow) WakeFile());
    return file && file->open(path) ? open(std::move(file)) : nullptr;
}

} // namespace mp3_file
