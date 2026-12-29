#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Checks GitHub for a newer release once OBS has finished loading, and offers to install it (Windows).
void updater_start(void);
void updater_stop(void);

#ifdef __cplusplus
}
#endif
