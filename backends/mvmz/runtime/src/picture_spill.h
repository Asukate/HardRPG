#pragma once
// The files on the memory card that hold compressed pictures while memory is
// short (SharedBytes::spill). They only mean something to the running game.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace picture_spill {
inline char g_folder[128] = "";
inline bool g_made = false;
inline std::atomic<unsigned> g_next{1}, g_saved{0}, g_loaded{0}, g_failed{0};
inline std::atomic<size_t> g_onCard{0};

// No std::string: this runs when memory is gone.
struct Path {
    char s[160];
    explicit Path(unsigned file) { snprintf(s, sizeof s, "%s/%u.bin", g_folder, file); }
};

// Folder for the files, "" = off. Removes what an earlier run left there.
inline void start(const char *folder) {
    g_made = false;
    snprintf(g_folder, sizeof g_folder, "%s", folder ? folder : "");
    if (!g_folder[0]) return;
    DIR *d = opendir(g_folder);
    if (!d) return;
    while (dirent *e = readdir(d)) {
        const size_t n = strlen(e->d_name);
        if (n > 4 && !strcmp(e->d_name + n - 4, ".bin"))
            unlink((std::string(g_folder) + "/" + e->d_name).c_str());
    }
    closedir(d);
}

// File number, 0 = the card refused.
inline unsigned save(const uint8_t *data, size_t size) {
    if (!g_folder[0] || !size) return 0;
    if (!g_made) {
        mkdir(g_folder, 0777);
        g_made = true;
    }
    const unsigned file = g_next.fetch_add(1);
    const Path path(file);
    const int fd = open(path.s, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = fd >= 0;
    for (size_t at = 0; ok && at < size;) {
        const ssize_t n = write(fd, data + at, size - at);
        if (n <= 0) ok = false;
        else at += (size_t)n;
    }
    if (fd >= 0 && close(fd) != 0) ok = false;
    if (!ok) {
        ++g_failed;
        if (fd >= 0) unlink(path.s);
        return 0;
    }
    ++g_saved;
    g_onCard += size;
    return file;
}

// Zeros if the card fails: a blank picture.
inline void load(unsigned file, uint8_t *out, size_t size) {
    const Path path(file);
    const int fd = open(path.s, O_RDONLY);
    size_t at = 0;
    while (fd >= 0 && at < size) {
        const ssize_t n = read(fd, out + at, size - at);
        if (n <= 0) break;
        at += (size_t)n;
    }
    if (fd >= 0) close(fd);
    ++g_loaded;
    if (at < size) {
        ++g_failed;
        memset(out, 0, size);
    }
}

inline void remove(unsigned file) {
    // The size is only for the log.
    struct stat st;
    const Path path(file);
    if (stat(path.s, &st) == 0) g_onCard -= (size_t)st.st_size;
    unlink(path.s);
}

struct Totals { unsigned saved, loaded, failed; size_t onCard; };
inline Totals totals() { return {g_saved.load(), g_loaded.load(), g_failed.load(), g_onCard.load()}; }
}
