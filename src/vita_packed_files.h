#pragma once
/* The files of a packed RGSS game, read out of hardrpg.pak (vita_packed_files.cpp).
 * For the wrappers of newlib's file calls; everything else just opens files. */
#include <psp2/io/stat.h>
#include <stddef.h>
#include <stdint.h>

struct _reent;

#ifdef __cplusplus
extern "C" {
#endif
/* Once, before the engine reads the game folder. What is wrong with the copy, or "". */
const char *vitaPackedStart(const char *gameFolder);

int vitaPackedOpen(struct _reent *r, const char *path);
int vitaPackedHas(int fd);
int vitaPackedRead(struct _reent *r, int fd, void *to, size_t n);
int64_t vitaPackedSeek(struct _reent *r, int fd, int64_t offset, int whence);
int vitaPackedFileSize(int fd, SceIoStat *st);
void vitaPackedClosing(int fd);
int vitaPackedStat(const char *path, SceIoStat *st, int *error);
uint32_t vitaPackedLooseSize(const char *path, uint32_t now);

int vitaPackedBeforeWrite(struct _reent *r, const char *path, int flags);
void vitaPackedWrote(const char *path);
int vitaPackedBeforeRename(struct _reent *r, const char *from, const char *to);
void vitaPackedRenamed(const char *from, const char *to);
int vitaPackedBeforeMkdir(struct _reent *r, const char *path);
int vitaPackedBeforeUnlink(struct _reent *r, const char *path);
void vitaPackedUnlinked(const char *path);
int vitaPackedBeforeRmdir(const char *path);
void vitaPackedRmdirDone(const char *path);
#ifdef __cplusplus
}
#endif
