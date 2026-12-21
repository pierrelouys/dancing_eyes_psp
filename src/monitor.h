/* monitor.h - background heartbeat/stall watcher (monitor.c). */
#ifndef MONITOR_H
#define MONITOR_H
void monitor_start(int game_thread_id);      /* thread at higher priority than the game; logs every 250 ms on change, full status every 2 s */
#endif
