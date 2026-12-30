#pragma once
/* Deep game folders run from a short path (see vita_deep_paths.c). */
#ifdef __cplusplus
extern "C" {
#endif
void vitaDeepPathsRecover(void);
void vitaDeepPathsPrepare(const char *gameFolder);
void vitaDeepPathsRestore(void);
int vitaDeepPathsActive(void);
#ifdef __cplusplus
}
#endif
