#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** Compose the static XP window chrome into every panel frame buffer. */
void sc_xpui_init(void);

/** Engine-thread hook: applies queued menu commands and rebuilds overlays. */
void sc_xpui_service(void);

/** Touch hook (panel coordinates). Returns true when the UI consumed it. */
bool sc_xpui_touch(int x, int y, bool down, bool move);

#ifdef __cplusplus
}
#endif
