/* Minimal always-on Vita startup telemetry.
 *
 * Unlike the verbose diagnostic logger, this is safe for release builds: it
 * writes only a handful of flushed phase markers and lets the RGSS title probe
 * report the exact elapsed wall time from process entry.
 */
#ifndef MKXPZ_VITA_STARTUP_TIMER_H
#define MKXPZ_VITA_STARTUP_TIMER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void vitaStartupTimerInit(void);
void vitaStartupTimerMark(const char *phase);
uint64_t vitaStartupTimerElapsedUs(void);
void vitaStartupTimerShutdown(void);
/* Keep this run's marks as startup-timing.prev.log: the next process
 * (a restart into the launcher or a game) starts the log again. */
void vitaStartupTimerKeep(void);
/* Every build: step i of this start (time from process entry). 1 when it is
 * there, 0 when another thread is still writing it, -1 after the last. */
int vitaStartupTimerStep(int i, const char **name, uint32_t *us);
/* Logs the steps of the start, once, at the first frame. */
void vitaStartupTimerReport(void);
/* Launcher bench builds only: the marks so far, in process time. */
int vitaStartupTimerBenchMarks(const char **phases, uint64_t *us, int max);

#ifdef __cplusplus
}
#endif

#endif
