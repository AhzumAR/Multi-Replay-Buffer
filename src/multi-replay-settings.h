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
void multi_replay_save_slot(size_t slot_index);
void multi_replay_save_all(void);
void multi_replay_toggle_obs_replay_buffer(void);
bool multi_replay_obs_replay_buffer_active(void);
bool multi_replay_output_is_active(void);
void multi_replay_register_dock(void);
void multi_replay_unregister_dock(void);
void multi_replay_show_dock(void);
void multi_replay_refresh_dock(void);

#ifdef __cplusplus
}
#endif
