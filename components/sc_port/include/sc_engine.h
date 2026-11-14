#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Ported Space Cadet engine entry point. Owns its own FreeRTOS task and
 * never returns (the game runs until reset).
 */
void sc_engine_start(void);

#ifdef __cplusplus
}
#endif
