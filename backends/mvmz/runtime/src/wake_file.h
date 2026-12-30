// A file that is read for minutes: a film, a long music track.
//
// The console can take open files away when it sleeps, and every later read of
// them fails. A read that comes up short before the end of the file opens the
// file again and is done once more. The card may need a moment after a wake,
// so opening is tried for up to about 0.8 s; after that each further read
// tries once, without waiting.
//
// Reads name their place, so nothing but the handle has to be restored.
// One thread at a time.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#ifdef VITA
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

class WakeFile {
public:
    WakeFile() = default;
    WakeFile(const WakeFile &) = delete;
    WakeFile &operator=(const WakeFile &) = delete;
    ~WakeFile() { close(); }

    bool open(const std::string &path) {
        close();
        path_ = path;
        start_ = 0;
        fd_ = openFile(path_);
        size_ = whole_ = fd_ < 0 ? 0 : sizeOf(fd_);
        return fd_ >= 0;
    }
    // Only size bytes from start: a file inside a packed game's container.
    bool open(const std::string &path, uint64_t start, uint64_t size) {
        if (!open(path)) return false;
        if (start > whole_ || size > whole_ - start) { close(); return false; }
        start_ = start;
        size_ = size;
        return true;
    }
    void close() {
        if (fd_ >= 0) closeFile(fd_);
        fd_ = -1;
        lost_ = false;
    }
    bool isOpen() const { return fd_ >= 0; }
    uint64_t size() const { return size_; }

    // How many bytes were read: fewer than n only at the end of the file, or
    // when it cannot be read any more.
    size_t readAt(void *to, size_t n, uint64_t at) {
        if (fd_ < 0 || at >= size_) return 0;
        n = (size_t)std::min<uint64_t>(n, size_ - at);
        size_t got = readAll(to, n, at);
        if (got == n) { lost_ = false; return got; }
        if (reopen()) got = readAll(to, n, at);
        lost_ = got != n;
        return got;
    }

private:
#ifdef VITA
    static int openFile(const std::string &p) { return sceIoOpen(p.c_str(), SCE_O_RDONLY, 0); }
    static void closeFile(int fd) { sceIoClose(fd); }
    static uint64_t sizeOf(int fd) { const SceOff n = sceIoLseek(fd, 0, SCE_SEEK_END); return n < 0 ? 0 : (uint64_t)n; }
    static int readSome(int fd, void *to, size_t n, uint64_t at) { return sceIoPread(fd, to, (SceSize)n, (SceOff)at); }
    static void pause(unsigned ms) { sceKernelDelayThread(ms * 1000); }
#else
    static int openFile(const std::string &p) { return ::open(p.c_str(), O_RDONLY | O_CLOEXEC); }
    static void closeFile(int fd) { ::close(fd); }
    static uint64_t sizeOf(int fd) { const off_t n = ::lseek(fd, 0, SEEK_END); return n < 0 ? 0 : (uint64_t)n; }
    static int readSome(int fd, void *to, size_t n, uint64_t at) { return (int)::pread(fd, to, n, (off_t)at); }
    static void pause(unsigned ms) { ::usleep(ms * 1000); }
#endif
    size_t readAll(void *to, size_t n, uint64_t at) const {
        size_t got = 0;
        while (got < n) {
            const int rc = readSome(fd_, (uint8_t *)to + got, std::min<size_t>(n - got, 4u << 20), start_ + at + got);
            if (rc <= 0) break;
            got += (size_t)rc;
        }
        return got;
    }
    bool works(int fd) const {
        char one;
        return readSome(fd, &one, 1, 0) == 1;
    }
    bool reopen() {
        // The number of a lost handle can be given to the next file that is opened, by any
        // thread. So look before opening, and leave a lost one alone instead of closing it.
        const bool lost = !works(fd_);
        for (unsigned wait = 50;; wait *= 2) {
            const int fresh = openFile(path_);
            if (fresh >= 0) {
                if (sizeOf(fresh) == whole_ && works(fresh)) {
                    if (!lost) closeFile(fd_);
                    fd_ = fresh;
                    fprintf(stderr, "[fs] %s opened again\n", path_.c_str());
                    return true;
                }
                closeFile(fresh);
            }
            if (lost_ || wait > 400) return false;
            pause(wait);
        }
    }

    std::string path_;
    int fd_ = -1;
    uint64_t size_ = 0, start_ = 0, whole_ = 0;
    bool lost_ = false;   // the last read failed for good
};
