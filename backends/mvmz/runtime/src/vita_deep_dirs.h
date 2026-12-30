// Deep game folders on the Vita: see vita_deep_dirs.c.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
// Puts back folders a crashed run left moved. Call first, before any game read.
void vitaDeepDirsRecover(void);
// Moves the game's too-deep folders to a short path for this run.
void vitaDeepDirsPrepare(const char *gameFolder);
// Moves them back; safe to call more than once.
void vitaDeepDirsRestore(void);
#ifdef __cplusplus
}
#endif
