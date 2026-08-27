#pragma once

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

size_t multi_replay_get_slot_count(void);
const char *multi_replay_get_slot_name(size_t slot_index);
bool multi_replay_get_slot_enabled(size_t slot_index);
int multi_replay_get_slot_seconds(size_t slot_index);
void multi_replay_set_slot_settings(size_t slot_index, bool enabled, int seconds);
void multi_replay_open_settings_dialog(void);

#ifdef __cplusplus
}
#endif
