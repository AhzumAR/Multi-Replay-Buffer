/*
Plugin Name
Copyright (C) <Year> <Developer> <Email Address>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <media-io/audio-io.h>
#include <media-io/video-io.h>
#include "multi-replay-settings.h"
#include <plugin-support.h>
#include <util/bmem.h>
#include <util/c99defs.h>
#include <util/config-file.h>
#include <util/darray.h>
#include <util/dstr.h>
#include <util/platform.h>
#include <util/pipe.h>
#include <util/threading.h>
#include <stdio.h>
#include <string.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define MULTI_REPLAY_OUTPUT_ID "multi_replay_buffer"
#define TEST_OUTPUT_ID "multi_replay_buffer_test_output"
#define PACKET_LOG_LIMIT 24
#define USEC_PER_SEC 1000000LL
#define MULTI_REPLAY_CONFIG_SECTION "MultiReplayBuffer"
#define MIN_REPLAY_SLOT_SECONDS 5
#define MAX_REPLAY_SLOT_SECONDS 1800
#ifdef _WIN32
#define FFMPEG_MUX_EXE "obs-ffmpeg-mux.exe"
#define FFMPEG_EXE "ffmpeg.exe"
#else
#define FFMPEG_MUX_EXE "obs-ffmpeg-mux"
#define FFMPEG_EXE "ffmpeg"
#endif

enum mux_packet_type {
	MUX_PACKET_VIDEO,
	MUX_PACKET_AUDIO,
	MUX_PACKET_CHANGE_FILE,
};

struct mux_packet_info {
	int64_t pts;
	int64_t dts;
	uint32_t size;
	uint32_t index;
	enum mux_packet_type type;
	bool keyframe;
};

struct replay_packet_entry {
	struct encoder_packet packet;
	int64_t dts_usec;
	size_t size;
};

struct replay_slot_config {
	const char *name;
	const char *enabled_config_key;
	const char *legacy_enabled_config_key;
	const char *seconds_config_key;
	int default_seconds;
};

typedef DARRAY(struct encoder_packet) mux_packet_array_t;

struct save_job {
	obs_output_t *output;
	const struct replay_slot_config *slot;
	mux_packet_array_t source_packets;
	struct dstr path;
};

struct trim_job {
	const struct replay_slot_config *slot;
	struct dstr source_path;
	struct dstr path;
};

struct test_output {
	obs_output_t *output;
};

struct multi_replay_output {
	obs_output_t *output;
	bool active;
	uint64_t video_packets;
	uint64_t audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];
	uint64_t trimmed_packets;
	uint64_t buffered_bytes;
	bool packet_mutex_initialized;
	bool has_packets;
	int64_t oldest_dts_usec;
	int64_t latest_dts_usec;
	pthread_mutex_t packet_mutex;
	DARRAY(struct replay_packet_entry) packet_buffer;
};

static const struct replay_slot_config replay_slots[] = {
	{"Slot 1", "Slot1Enabled", "Slot30Enabled", "Slot1Seconds", 30},
	{"Slot 2", "Slot2Enabled", "Slot60Enabled", "Slot2Seconds", 60},
	{"Slot 3", "Slot3Enabled", "Slot120Enabled", "Slot3Seconds", 120},
};

static const size_t replay_slot_indices[] = {0, 1, 2};

static obs_output_t *multi_replay_output;
static obs_output_t *packet_logger_output;
static size_t packet_logger_packets_logged;
static uint64_t packet_logger_video_packets;
static uint64_t packet_logger_audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];
static obs_hotkey_id save_slot_hotkeys[3] = {
	OBS_INVALID_HOTKEY_ID,
	OBS_INVALID_HOTKEY_ID,
	OBS_INVALID_HOTKEY_ID,
};
static obs_hotkey_id save_all_hotkey = OBS_INVALID_HOTKEY_ID;
static bool replay_slot_enabled[3] = {true, true, true};
static int replay_slot_seconds[3] = {30, 60, 120};
static bool replay_slot_settings_mutex_initialized;
static pthread_mutex_t replay_slot_settings_mutex;
static bool save_threads_mutex_initialized;
static pthread_mutex_t save_threads_mutex;
static DARRAY(pthread_t) save_threads;
static bool pending_slot_saves[3];
static bool replay_save_request_active;

static void copy_replay_buffer_encoders(obs_output_t *target_output, obs_output_t *source_output);
static void release_multi_replay_output(void);
static bool start_multi_replay_output_from_replay_buffer(void);
static void remember_save_thread(pthread_t thread);
static void queue_replay_slot_save(size_t slot_index);
static void queue_all_replay_slot_saves(void);

static const char *packet_type_name(const struct encoder_packet *pkt)
{
	return pkt->type == OBS_ENCODER_VIDEO ? "video" : "audio";
}

static void wait_for_output_to_stop(obs_output_t *output)
{
	for (int i = 0; i < 100 && obs_output_active(output); i++)
		os_sleep_ms(10);
}

static void log_audio_counts(const char *label, const uint64_t *audio_packets)
{
	obs_log(LOG_INFO, "%s audio_tracks=[%llu,%llu,%llu,%llu,%llu,%llu]", label,
		(unsigned long long)audio_packets[0],
		(unsigned long long)audio_packets[1],
		(unsigned long long)audio_packets[2],
		(unsigned long long)audio_packets[3],
		(unsigned long long)audio_packets[4],
		(unsigned long long)audio_packets[5]);
}

size_t multi_replay_get_slot_count(void)
{
	return sizeof(replay_slots) / sizeof(replay_slots[0]);
}

static size_t replay_slot_count(void)
{
	return multi_replay_get_slot_count();
}

const char *multi_replay_get_slot_name(size_t slot_index)
{
	if (slot_index >= replay_slot_count())
		return "";

	return replay_slots[slot_index].name;
}

static int clamp_replay_slot_seconds(int seconds)
{
	if (seconds < MIN_REPLAY_SLOT_SECONDS)
		return MIN_REPLAY_SLOT_SECONDS;
	if (seconds > MAX_REPLAY_SLOT_SECONDS)
		return MAX_REPLAY_SLOT_SECONDS;

	return seconds;
}

bool multi_replay_get_slot_enabled(size_t slot_index)
{
	bool enabled = false;

	if (slot_index >= replay_slot_count())
		return false;

	if (!replay_slot_settings_mutex_initialized)
		return replay_slot_enabled[slot_index];

	pthread_mutex_lock(&replay_slot_settings_mutex);
	enabled = replay_slot_enabled[slot_index];
	pthread_mutex_unlock(&replay_slot_settings_mutex);

	return enabled;
}

static bool replay_slot_is_enabled(size_t slot_index)
{
	return multi_replay_get_slot_enabled(slot_index);
}

int multi_replay_get_slot_seconds(size_t slot_index)
{
	int seconds = 0;

	if (slot_index >= replay_slot_count())
		return 0;

	if (!replay_slot_settings_mutex_initialized)
		return replay_slot_seconds[slot_index];

	pthread_mutex_lock(&replay_slot_settings_mutex);
	seconds = replay_slot_seconds[slot_index];
	pthread_mutex_unlock(&replay_slot_settings_mutex);

	return seconds;
}

static int max_replay_slot_duration_sec(void)
{
	int max_seconds = 0;

	if (replay_slot_settings_mutex_initialized)
		pthread_mutex_lock(&replay_slot_settings_mutex);

	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (!replay_slot_enabled[i])
			continue;

		if (replay_slot_seconds[i] > max_seconds)
			max_seconds = replay_slot_seconds[i];
	}

	if (replay_slot_settings_mutex_initialized)
		pthread_mutex_unlock(&replay_slot_settings_mutex);

	return max_seconds;
}

static void set_replay_slot_settings(size_t slot_index, bool enabled, int seconds)
{
	if (slot_index >= replay_slot_count())
		return;

	if (replay_slot_settings_mutex_initialized)
		pthread_mutex_lock(&replay_slot_settings_mutex);

	replay_slot_enabled[slot_index] = enabled;
	replay_slot_seconds[slot_index] = clamp_replay_slot_seconds(seconds);

	if (replay_slot_settings_mutex_initialized)
		pthread_mutex_unlock(&replay_slot_settings_mutex);
}

static void save_replay_slot_settings(void)
{
	config_t *config = obs_frontend_get_profile_config();

	if (!config)
		return;

	for (size_t i = 0; i < replay_slot_count(); i++) {
		config_set_bool(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].enabled_config_key,
				replay_slot_is_enabled(i));
		config_set_int(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].seconds_config_key,
			       multi_replay_get_slot_seconds(i));
	}

	config_save_safe(config, "tmp", NULL);
}

static void load_replay_slot_settings(void)
{
	config_t *config = obs_frontend_get_profile_config();

	if (!config)
		return;

	for (size_t i = 0; i < replay_slot_count(); i++) {
		bool enabled = true;

		config_set_default_bool(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].enabled_config_key, true);
		config_set_default_int(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].seconds_config_key,
				       replay_slots[i].default_seconds);

		if (config_has_user_value(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].enabled_config_key))
			enabled = config_get_bool(config, MULTI_REPLAY_CONFIG_SECTION, replay_slots[i].enabled_config_key);
		else if (config_has_user_value(config, MULTI_REPLAY_CONFIG_SECTION,
					       replay_slots[i].legacy_enabled_config_key))
			enabled = config_get_bool(config, MULTI_REPLAY_CONFIG_SECTION,
						  replay_slots[i].legacy_enabled_config_key);

		set_replay_slot_settings(i, enabled,
					 (int)config_get_int(config, MULTI_REPLAY_CONFIG_SECTION,
							     replay_slots[i].seconds_config_key));
	}
}

void multi_replay_set_slot_settings(size_t slot_index, bool enabled, int seconds)
{
	if (slot_index >= replay_slot_count())
		return;

	set_replay_slot_settings(slot_index, enabled, seconds);
	save_replay_slot_settings();

	obs_log(LOG_INFO, "replay slot '%s' %s at %d seconds", replay_slots[slot_index].name,
		enabled ? "enabled" : "disabled", multi_replay_get_slot_seconds(slot_index));
	multi_replay_refresh_dock();
}

static size_t replay_slot_index_from_config(const struct replay_slot_config *slot)
{
	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (slot == &replay_slots[i])
			return i;
	}

	return DARRAY_INVALID;
}

static int replay_slot_config_seconds(const struct replay_slot_config *slot)
{
	const size_t slot_index = replay_slot_index_from_config(slot);

	if (slot_index == DARRAY_INVALID)
		return MIN_REPLAY_SLOT_SECONDS;

	return multi_replay_get_slot_seconds(slot_index);
}

static void copy_encoder_packet(struct encoder_packet *dst, const struct encoder_packet *src)
{
	long *refs = NULL;

	*dst = *src;

	if (!src->data || !src->size) {
		dst->data = NULL;
		dst->size = 0;
		return;
	}

	refs = bmalloc(src->size + sizeof(*refs));
	*refs = 1;
	dst->data = (uint8_t *)(refs + 1);
	memcpy(dst->data, src->data, src->size);
}

static void reset_packet_buffer_tracking(struct multi_replay_output *context)
{
	context->trimmed_packets = 0;
	context->buffered_bytes = 0;
	context->has_packets = false;
	context->oldest_dts_usec = 0;
	context->latest_dts_usec = 0;
}

static void release_packet_entries(struct multi_replay_output *context, size_t start, size_t end)
{
	if (end <= start)
		return;

	for (size_t i = start; i < end; i++) {
		struct replay_packet_entry *entry = &context->packet_buffer.array[i];

		if (context->buffered_bytes >= entry->size)
			context->buffered_bytes -= entry->size;
		else
			context->buffered_bytes = 0;

		obs_encoder_packet_release(&entry->packet);
	}
}

static void update_packet_time_bounds_locked(struct multi_replay_output *context)
{
	if (!context->packet_buffer.num) {
		context->has_packets = false;
		context->oldest_dts_usec = 0;
		context->latest_dts_usec = 0;
		return;
	}

	context->has_packets = true;
	context->oldest_dts_usec = context->packet_buffer.array[0].dts_usec;
	context->latest_dts_usec = context->packet_buffer.array[0].dts_usec;

	for (size_t i = 1; i < context->packet_buffer.num; i++) {
		const int64_t dts_usec = context->packet_buffer.array[i].dts_usec;

		if (dts_usec < context->oldest_dts_usec)
			context->oldest_dts_usec = dts_usec;
		if (dts_usec > context->latest_dts_usec)
			context->latest_dts_usec = dts_usec;
	}
}

static void trim_old_packets_locked(struct multi_replay_output *context)
{
	const int max_seconds = max_replay_slot_duration_sec();
	const int64_t keep_after = context->latest_dts_usec - (int64_t)max_seconds * USEC_PER_SEC;
	size_t keep_index = 0;
	size_t keyframe_before_keep_after = DARRAY_INVALID;

	if (!context->has_packets)
		return;

	if (max_seconds <= 0) {
		const size_t packet_count = context->packet_buffer.num;

		release_packet_entries(context, 0, packet_count);
		context->trimmed_packets += packet_count;
		da_clear(context->packet_buffer);
		update_packet_time_bounds_locked(context);
		return;
	}

	for (size_t i = 0; i < context->packet_buffer.num; i++) {
		struct replay_packet_entry *entry = &context->packet_buffer.array[i];

		if (entry->packet.type == OBS_ENCODER_VIDEO && entry->packet.keyframe &&
		    entry->dts_usec <= keep_after) {
			keyframe_before_keep_after = i;
		}

		if (entry->dts_usec >= keep_after) {
			keep_index = keyframe_before_keep_after != DARRAY_INVALID ? keyframe_before_keep_after : i;
			break;
		}
	}

	if (keep_index == 0)
		return;

	release_packet_entries(context, 0, keep_index);
	context->trimmed_packets += keep_index;
	da_erase_range(context->packet_buffer, 0, keep_index);
	update_packet_time_bounds_locked(context);
}

static void clear_packet_buffer(struct multi_replay_output *context)
{
	if (!context)
		return;

	if (context->packet_mutex_initialized)
		pthread_mutex_lock(&context->packet_mutex);

	release_packet_entries(context, 0, context->packet_buffer.num);
	da_free(context->packet_buffer);
	reset_packet_buffer_tracking(context);

	if (context->packet_mutex_initialized)
		pthread_mutex_unlock(&context->packet_mutex);
}

static void store_packet_in_buffer(struct multi_replay_output *context, const struct encoder_packet *packet)
{
	struct replay_packet_entry entry = {0};

	copy_encoder_packet(&entry.packet, packet);
	entry.dts_usec = packet->dts_usec;
	entry.size = packet->size;

	pthread_mutex_lock(&context->packet_mutex);

	da_push_back(context->packet_buffer, &entry);
	context->buffered_bytes += entry.size;

	if (!context->has_packets) {
		context->has_packets = true;
		context->oldest_dts_usec = entry.dts_usec;
		context->latest_dts_usec = entry.dts_usec;
	} else {
		if (entry.dts_usec < context->oldest_dts_usec)
			context->oldest_dts_usec = entry.dts_usec;
		if (entry.dts_usec > context->latest_dts_usec)
			context->latest_dts_usec = entry.dts_usec;
	}

	trim_old_packets_locked(context);

	pthread_mutex_unlock(&context->packet_mutex);
}

static size_t find_replay_slot_start_locked(struct multi_replay_output *context, int seconds)
{
	const int64_t keep_after = context->latest_dts_usec - (int64_t)seconds * USEC_PER_SEC;
	size_t keyframe_before_keep_after = DARRAY_INVALID;
	size_t first_keyframe_after_keep_after = DARRAY_INVALID;
	size_t first_packet_after_keep_after = DARRAY_INVALID;

	for (size_t i = 0; i < context->packet_buffer.num; i++) {
		struct replay_packet_entry *entry = &context->packet_buffer.array[i];

		if (entry->dts_usec >= keep_after && first_packet_after_keep_after == DARRAY_INVALID)
			first_packet_after_keep_after = i;

		if (entry->packet.type != OBS_ENCODER_VIDEO || !entry->packet.keyframe)
			continue;

		if (entry->dts_usec <= keep_after)
			keyframe_before_keep_after = i;
		else if (first_keyframe_after_keep_after == DARRAY_INVALID)
			first_keyframe_after_keep_after = i;
	}

	if (keyframe_before_keep_after != DARRAY_INVALID)
		return keyframe_before_keep_after;
	if (first_keyframe_after_keep_after != DARRAY_INVALID)
		return first_keyframe_after_keep_after;
	if (first_packet_after_keep_after != DARRAY_INVALID)
		return first_packet_after_keep_after;

	return DARRAY_INVALID;
}

static void release_mux_packet_array(mux_packet_array_t *packets)
{
	for (size_t i = 0; i < packets->num; i++)
		obs_encoder_packet_release(&packets->array[i]);

	da_free(*packets);
}

static void find_best_filename(struct dstr *path, bool space)
{
	int num = 2;
	const char *ext = strrchr(path->array, '.');

	if (!os_file_exists(path->array) || !ext)
		return;

	const size_t extstart = ext - path->array;
	struct dstr testpath;
	dstr_init_copy_dstr(&testpath, path);

	for (;;) {
		dstr_resize(&testpath, extstart);
		dstr_catf(&testpath, space ? " (%d)" : "_%d", num++);
		dstr_cat(&testpath, ext);

		if (!os_file_exists(testpath.array)) {
			dstr_free(path);
			dstr_init_move(path, &testpath);
			break;
		}
	}
}

static bool generate_replay_slot_path(const struct replay_slot_config *slot, struct dstr *path)
{
	obs_output_t *replay_output = obs_frontend_get_replay_buffer_output();
	if (!replay_output)
		return false;

	obs_data_t *settings = obs_output_get_settings(replay_output);
	const char *directory = obs_data_get_string(settings, "directory");
	const char *format = obs_data_get_string(settings, "format");
	const char *extension = obs_data_get_string(settings, "extension");
	const bool allow_spaces = obs_data_get_bool(settings, "allow_spaces");
	char *filename = os_generate_formatted_filename(extension && *extension ? extension : "mp4", allow_spaces,
							format && *format ? format : "%CCYY-%MM-%DD %hh-%mm-%ss");

	dstr_copy(path, directory && *directory ? directory : ".");
	dstr_replace(path, "\\", "/");
	if (dstr_end(path) != '/')
		dstr_cat_ch(path, '/');
	dstr_cat(path, filename);

	bfree(filename);
	obs_data_release(settings);
	obs_output_release(replay_output);

	char *slash = strrchr(path->array, '/');
	const char *dot = strrchr(path->array, '.');
	if (!dot || (slash && dot < slash))
		dot = path->array + path->len;

	const size_t extstart = dot - path->array;
	struct dstr ext;
	dstr_init_copy(&ext, dot);
	dstr_resize(path, extstart);
	dstr_catf(path, allow_spaces ? " Multi Replay Buffer %ds" : "_Multi_Replay_Buffer_%ds",
		  replay_slot_config_seconds(slot));
	dstr_cat_dstr(path, &ext);
	dstr_free(&ext);

	slash = strrchr(path->array, '/');
	if (slash) {
		*slash = 0;
		os_mkdirs(path->array);
		*slash = '/';
	}

	find_best_filename(path, allow_spaces);
	return true;
}

static bool generate_replay_slot_path_from_source(const char *source_path, const struct replay_slot_config *slot,
						  struct dstr *path)
{
	if (!source_path || !*source_path)
		return false;

	dstr_copy(path, source_path);
	dstr_replace(path, "\\", "/");

	char *slash = strrchr(path->array, '/');
	const char *dot = strrchr(path->array, '.');
	if (!dot || (slash && dot < slash))
		dot = path->array + path->len;

	const size_t extstart = dot - path->array;
	struct dstr ext;
	dstr_init_copy(&ext, dot);
	dstr_resize(path, extstart);
	dstr_catf(path, " Multi Replay Buffer %ds", replay_slot_config_seconds(slot));
	dstr_cat_dstr(path, &ext);
	dstr_free(&ext);

	slash = strrchr(path->array, '/');
	if (slash) {
		*slash = 0;
		os_mkdirs(path->array);
		*slash = '/';
	}

	find_best_filename(path, true);
	return true;
}

static void cleanup_trim_job(struct trim_job *job)
{
	if (!job)
		return;

	dstr_free(&job->source_path);
	dstr_free(&job->path);
	bfree(job);
}

static bool find_ffmpeg_executable(struct dstr *path)
{
	char *module_ffmpeg = obs_module_file("bin/" FFMPEG_EXE);
	if (module_ffmpeg && os_file_exists(module_ffmpeg)) {
		dstr_copy(path, module_ffmpeg);
		bfree(module_ffmpeg);
		return true;
	}
	bfree(module_ffmpeg);

	char *obs_bin_ffmpeg = os_get_executable_path_ptr(FFMPEG_EXE);
	if (obs_bin_ffmpeg && os_file_exists(obs_bin_ffmpeg)) {
		dstr_copy(path, obs_bin_ffmpeg);
		bfree(obs_bin_ffmpeg);
		return true;
	}
	bfree(obs_bin_ffmpeg);

	dstr_copy(path, FFMPEG_EXE);
	return true;
}

static bool trim_replay_file_with_ffmpeg(const struct trim_job *job)
{
	struct dstr ffmpeg_path = {0};

	if (!find_ffmpeg_executable(&ffmpeg_path)) {
		obs_log(LOG_WARNING, "could not locate ffmpeg for replay slot '%s'", job->slot->name);
		return false;
	}

	os_process_args_t *args = os_process_args_create(ffmpeg_path.array);
	dstr_free(&ffmpeg_path);
	if (!args)
		return false;

	os_process_args_add_arg(args, "-hide_banner");
	os_process_args_add_arg(args, "-loglevel");
	os_process_args_add_arg(args, "error");
	os_process_args_add_arg(args, "-y");
	os_process_args_add_arg(args, "-sseof");
	os_process_args_add_argf(args, "-%d", replay_slot_config_seconds(job->slot));
	os_process_args_add_arg(args, "-i");
	os_process_args_add_arg(args, job->source_path.array);
	os_process_args_add_arg(args, "-map");
	os_process_args_add_arg(args, "0");
	os_process_args_add_arg(args, "-c");
	os_process_args_add_arg(args, "copy");
	os_process_args_add_arg(args, "-avoid_negative_ts");
	os_process_args_add_arg(args, "make_zero");
	os_process_args_add_arg(args, job->path.array);

	os_process_pipe_t *pipe = os_process_pipe_create2(args, "r");
	os_process_args_destroy(args);

	if (!pipe) {
		obs_log(LOG_WARNING, "failed to start ffmpeg for replay slot '%s'", job->slot->name);
		return false;
	}

	const int code = os_process_pipe_destroy(pipe);
	if (code != 0) {
		obs_log(LOG_WARNING, "ffmpeg exited with code %d for replay slot '%s'", code, job->slot->name);
		return false;
	}

	return os_file_exists(job->path.array);
}

static void *trim_replay_slot_thread(void *data)
{
	struct trim_job *job = data;

	obs_log(LOG_INFO, "background trim started for replay slot '%s' from '%s' to '%s'", job->slot->name,
		job->source_path.array, job->path.array);

	if (trim_replay_file_with_ffmpeg(job))
		obs_log(LOG_INFO, "saved replay slot '%s' to '%s'", job->slot->name, job->path.array);
	else
		obs_log(LOG_WARNING, "failed to save replay slot '%s' to '%s'", job->slot->name, job->path.array);

	cleanup_trim_job(job);
	return NULL;
}

static void queue_replay_slot_trim(const char *source_path, size_t slot_index)
{
	struct trim_job *job = NULL;
	pthread_t thread;

	if (slot_index >= replay_slot_count())
		return;

	job = bzalloc(sizeof(*job));
	job->slot = &replay_slots[slot_index];
	dstr_init_copy(&job->source_path, source_path);

	if (!generate_replay_slot_path_from_source(source_path, job->slot, &job->path)) {
		obs_log(LOG_WARNING, "failed to generate output path for replay slot '%s'", job->slot->name);
		goto cleanup;
	}

	if (pthread_create(&thread, NULL, trim_replay_slot_thread, job) != 0) {
		obs_log(LOG_WARNING, "failed to create background trim thread for replay slot '%s'", job->slot->name);
		goto cleanup;
	}

	remember_save_thread(thread);
	return;

cleanup:
	cleanup_trim_job(job);
}

static bool snapshot_replay_slot_packets(struct multi_replay_output *context, const struct replay_slot_config *slot,
					 mux_packet_array_t *packets, uint64_t *bytes, size_t *video_packets,
					 size_t *audio_packets, double *span_sec)
{
	size_t start_index;
	int64_t start_dts_usec = 0;
	int64_t end_dts_usec = 0;

	pthread_mutex_lock(&context->packet_mutex);

	start_index = find_replay_slot_start_locked(context, replay_slot_config_seconds(slot));
	if (start_index == DARRAY_INVALID) {
		pthread_mutex_unlock(&context->packet_mutex);
		obs_log(LOG_WARNING, "replay slot '%s' has no packets buffered yet", slot->name);
		return false;
	}

	da_reserve(*packets, context->packet_buffer.num - start_index);

	start_dts_usec = context->packet_buffer.array[start_index].dts_usec;
	end_dts_usec = context->latest_dts_usec;

	for (size_t i = start_index; i < context->packet_buffer.num; i++) {
		struct replay_packet_entry *entry = &context->packet_buffer.array[i];
		struct encoder_packet packet;

		obs_encoder_packet_ref(&packet, &entry->packet);
		da_push_back(*packets, &packet);

		*bytes += entry->size;
		if (entry->packet.type == OBS_ENCODER_VIDEO)
			(*video_packets)++;
		else
			(*audio_packets)++;
	}

	pthread_mutex_unlock(&context->packet_mutex);

	*span_sec = (double)(end_dts_usec - start_dts_usec) / (double)USEC_PER_SEC;
	return true;
}

static int64_t packet_pts_usec(const struct encoder_packet *packet)
{
	return packet->timebase_den ? packet->pts * USEC_PER_SEC / packet->timebase_den : packet->dts_usec;
}

static void insert_adjusted_mux_packet(mux_packet_array_t *packets, struct encoder_packet *packet,
				       int64_t video_dts_offset, int64_t *audio_dts_usec_offsets,
				       int64_t video_pts_offset, int64_t *audio_dts_offsets)
{
	struct encoder_packet adjusted;
	size_t idx;

	obs_encoder_packet_ref(&adjusted, packet);

	if (adjusted.type == OBS_ENCODER_VIDEO) {
		adjusted.dts_usec -= video_dts_offset;
		adjusted.dts -= video_pts_offset;
		adjusted.pts -= video_pts_offset;
	} else if (adjusted.track_idx < MAX_OUTPUT_AUDIO_ENCODERS) {
		adjusted.dts_usec -= audio_dts_usec_offsets[adjusted.track_idx];
		adjusted.dts -= audio_dts_offsets[adjusted.track_idx];
		adjusted.pts -= audio_dts_offsets[adjusted.track_idx];
	}

	for (idx = packets->num; idx > 0; idx--) {
		struct encoder_packet *existing = packets->array + (idx - 1);
		if (existing->dts_usec < adjusted.dts_usec)
			break;
	}

	da_insert(*packets, idx, &adjusted);
}

static void build_adjusted_mux_packets(mux_packet_array_t *dst, mux_packet_array_t *src)
{
	bool found_video = false;
	bool found_audio[MAX_OUTPUT_AUDIO_ENCODERS] = {0};
	int64_t video_dts_offset = 0;
	int64_t video_pts_offset = 0;
	int64_t audio_dts_usec_offsets[MAX_OUTPUT_AUDIO_ENCODERS] = {0};
	int64_t audio_dts_offsets[MAX_OUTPUT_AUDIO_ENCODERS] = {0};

	da_reserve(*dst, src->num);

	for (size_t i = 0; i < src->num; i++) {
		struct encoder_packet *packet = &src->array[i];

		if (packet->type == OBS_ENCODER_VIDEO) {
			if (!found_video) {
				video_pts_offset = packet->pts;
				video_dts_offset = packet_pts_usec(packet);
				found_video = true;
			}
		} else if (packet->track_idx < MAX_OUTPUT_AUDIO_ENCODERS && !found_audio[packet->track_idx]) {
			found_audio[packet->track_idx] = true;
			audio_dts_usec_offsets[packet->track_idx] = packet->dts_usec;
			audio_dts_offsets[packet->track_idx] = packet->dts;
		}

		insert_adjusted_mux_packet(dst, packet, video_dts_offset, audio_dts_usec_offsets, video_pts_offset,
					   audio_dts_offsets);
	}
}

static int video_color_primaries(const struct video_output_info *info)
{
	if (!info)
		return 2;

	switch (info->colorspace) {
	case VIDEO_CS_601:
		return 6;
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
	case VIDEO_CS_SRGB:
		return 1;
	case VIDEO_CS_2100_PQ:
	case VIDEO_CS_2100_HLG:
		return 9;
	}

	return 2;
}

static int video_color_transfer(const struct video_output_info *info)
{
	if (!info)
		return 2;

	switch (info->colorspace) {
	case VIDEO_CS_601:
		return 6;
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
		return 1;
	case VIDEO_CS_SRGB:
		return 13;
	case VIDEO_CS_2100_PQ:
		return 16;
	case VIDEO_CS_2100_HLG:
		return 18;
	}

	return 2;
}

static int video_color_space(const struct video_output_info *info)
{
	if (!info)
		return 2;

	switch (info->colorspace) {
	case VIDEO_CS_601:
		return 6;
	case VIDEO_CS_DEFAULT:
	case VIDEO_CS_709:
	case VIDEO_CS_SRGB:
		return 1;
	case VIDEO_CS_2100_PQ:
	case VIDEO_CS_2100_HLG:
		return 9;
	}

	return 2;
}

static int video_color_range(const struct video_output_info *info)
{
	if (!info)
		return 0;

	return info->range == VIDEO_RANGE_FULL ? 2 : 1;
}

static int video_codec_tag(obs_encoder_t *video_encoder)
{
	obs_data_t *settings = obs_encoder_get_settings(video_encoder);
	int codec_tag = (int)obs_data_get_int(settings, "codec_type");

	obs_data_release(settings);

#ifdef _WIN32
	codec_tag = ((codec_tag >> 24) & 0x000000FF) | ((codec_tag << 8) & 0x00FF0000) |
		    ((codec_tag >> 8) & 0x0000FF00) | ((codec_tag << 24) & 0xFF000000);
#endif

	return codec_tag;
}

static void add_video_encoder_params(os_process_args_t *args, obs_output_t *output, obs_encoder_t *video_encoder)
{
	obs_data_t *settings = obs_encoder_get_settings(video_encoder);
	const int bitrate = (int)obs_data_get_int(settings, "bitrate");
	video_t *video = obs_get_video();
	const struct video_output_info *info = video_output_get_info(video);

	obs_data_release(settings);

	os_process_args_add_arg(args, obs_encoder_get_codec(video_encoder));
	os_process_args_add_argf(args, "%d", bitrate);
	os_process_args_add_argf(args, "%d", (int)obs_encoder_get_width(video_encoder));
	os_process_args_add_argf(args, "%d", (int)obs_encoder_get_height(video_encoder));
	os_process_args_add_argf(args, "%d", video_color_primaries(info));
	os_process_args_add_argf(args, "%d", video_color_transfer(info));
	os_process_args_add_argf(args, "%d", video_color_space(info));
	os_process_args_add_argf(args, "%d", video_color_range(info));
	os_process_args_add_arg(args, "0");
	os_process_args_add_arg(args, "0");
	os_process_args_add_argf(args, "%d", info ? (int)info->fps_num : 60);
	os_process_args_add_argf(args, "%d", info ? (int)info->fps_den : 1);
	os_process_args_add_argf(args, "%d", video_codec_tag(video_encoder));
}

static void add_audio_encoder_params(os_process_args_t *args, obs_encoder_t *audio_encoder)
{
	obs_data_t *settings = obs_encoder_get_settings(audio_encoder);
	const int bitrate = (int)obs_data_get_int(settings, "bitrate");
	audio_t *audio = obs_get_audio();

	obs_data_release(settings);

	os_process_args_add_arg(args, obs_encoder_get_name(audio_encoder));
	os_process_args_add_argf(args, "%d", bitrate);
	os_process_args_add_argf(args, "%d", (int)obs_encoder_get_sample_rate(audio_encoder));
	os_process_args_add_argf(args, "%d", (int)obs_encoder_get_frame_size(audio_encoder));
	os_process_args_add_arg(args, "0");
	os_process_args_add_argf(args, "%d", (int)audio_output_get_channels(audio));
}

static os_process_pipe_t *start_mux_pipe(obs_output_t *output, const char *path, const char *muxer_settings)
{
	obs_encoder_t *video_encoder = obs_output_get_video_encoder(output);
	obs_encoder_t *audio_encoders[MAX_OUTPUT_AUDIO_ENCODERS] = {0};
	int audio_tracks = 0;
	char *exe = os_get_executable_path_ptr(FFMPEG_MUX_EXE);
	os_process_args_t *args = NULL;
	os_process_pipe_t *pipe = NULL;

	for (; audio_tracks < MAX_OUTPUT_AUDIO_ENCODERS; audio_tracks++) {
		audio_encoders[audio_tracks] = obs_output_get_audio_encoder(output, audio_tracks);
		if (!audio_encoders[audio_tracks])
			break;
	}

	if (!exe) {
		obs_log(LOG_ERROR, "failed to find %s", FFMPEG_MUX_EXE);
		return NULL;
	}

	args = os_process_args_create(exe);
	bfree(exe);

	os_process_args_add_arg(args, path);
	os_process_args_add_argf(args, "%d", video_encoder ? 1 : 0);
	os_process_args_add_argf(args, "%d", audio_tracks);

	if (video_encoder)
		add_video_encoder_params(args, output, video_encoder);

	if (audio_tracks) {
		os_process_args_add_arg(args, obs_encoder_get_codec(audio_encoders[0]));
		for (int i = 0; i < audio_tracks; i++)
			add_audio_encoder_params(args, audio_encoders[i]);
	}

	os_process_args_add_arg(args, "");
	os_process_args_add_arg(args, muxer_settings ? muxer_settings : "");

	obs_log(LOG_INFO,
		"starting muxer: path='%s' video=%s width=%u height=%u audio_tracks=%d audio_codec=%s muxer_settings='%s'",
		path, video_encoder ? obs_encoder_get_codec(video_encoder) : "none",
		video_encoder ? obs_encoder_get_width(video_encoder) : 0,
		video_encoder ? obs_encoder_get_height(video_encoder) : 0, audio_tracks,
		audio_tracks ? obs_encoder_get_codec(audio_encoders[0]) : "none",
		muxer_settings ? muxer_settings : "");

	pipe = os_process_pipe_create2(args, "w");
	os_process_args_destroy(args);

	return pipe;
}

static bool write_mux_packet(os_process_pipe_t *pipe, const struct encoder_packet *packet)
{
	const bool is_video = packet->type == OBS_ENCODER_VIDEO;
	struct mux_packet_info info = {
		.pts = packet->pts,
		.dts = packet->dts,
		.size = (uint32_t)packet->size,
		.index = (uint32_t)packet->track_idx,
		.type = is_video ? MUX_PACKET_VIDEO : MUX_PACKET_AUDIO,
		.keyframe = packet->keyframe,
	};

	if (packet->size > UINT32_MAX) {
		obs_log(LOG_WARNING, "mux packet too large to write: size=%zu", packet->size);
		return false;
	}

	if (os_process_pipe_write(pipe, (const uint8_t *)&info, sizeof(info)) != sizeof(info))
		return false;

	if (packet->size && os_process_pipe_write(pipe, packet->data, packet->size) != packet->size)
		return false;

	return true;
}

static bool write_mux_headers(os_process_pipe_t *pipe, obs_output_t *output)
{
	struct encoder_packet header = {0};
	obs_encoder_t *video_encoder = obs_output_get_video_encoder(output);

	if (video_encoder) {
		header.type = OBS_ENCODER_VIDEO;
		header.timebase_den = 1;

		if (!obs_encoder_get_extra_data(video_encoder, &header.data, &header.size) ||
		    !write_mux_packet(pipe, &header))
			return false;
	}

	for (size_t i = 0; i < MAX_OUTPUT_AUDIO_ENCODERS; i++) {
		obs_encoder_t *audio_encoder = obs_output_get_audio_encoder(output, i);
		if (!audio_encoder)
			break;

		memset(&header, 0, sizeof(header));
		header.type = OBS_ENCODER_AUDIO;
		header.timebase_den = 1;
		header.track_idx = i;

		if (!obs_encoder_get_extra_data(audio_encoder, &header.data, &header.size) ||
		    !write_mux_packet(pipe, &header))
			return false;
	}

	return true;
}

static bool get_replay_muxer_settings(struct dstr *muxer_settings)
{
	obs_output_t *replay_output = obs_frontend_get_replay_buffer_output();
	if (!replay_output)
		return false;

	obs_data_t *settings = obs_output_get_settings(replay_output);
	dstr_copy(muxer_settings, obs_data_get_string(settings, "muxer_settings"));
	obs_data_release(settings);
	obs_output_release(replay_output);
	return true;
}

static void log_muxer_stderr(os_process_pipe_t *pipe, const char *slot_name)
{
	char error[2048];
	size_t len = os_process_pipe_read_err(pipe, (uint8_t *)error, sizeof(error) - 1);

	if (!len)
		return;

	error[len] = 0;
	obs_log(LOG_WARNING, "muxer stderr for replay slot '%s': %s", slot_name, error);
}

static bool write_replay_slot_file(obs_output_t *output, const struct replay_slot_config *slot,
				   mux_packet_array_t *source_packets, const char *path)
{
	mux_packet_array_t mux_packets;
	struct dstr muxer_settings = {0};
	os_process_pipe_t *pipe = NULL;
	bool success = false;

	da_init(mux_packets);
	build_adjusted_mux_packets(&mux_packets, source_packets);

	if (!get_replay_muxer_settings(&muxer_settings))
		dstr_copy(&muxer_settings, "");

	pipe = start_mux_pipe(output, path, muxer_settings.array);
	if (!pipe) {
		obs_log(LOG_WARNING, "failed to start muxer for replay slot '%s'", slot->name);
		goto cleanup;
	}

	if (!write_mux_headers(pipe, output)) {
		obs_log(LOG_WARNING, "failed to write mux headers for replay slot '%s'", slot->name);
		log_muxer_stderr(pipe, slot->name);
		goto cleanup;
	}

	for (size_t i = 0; i < mux_packets.num; i++) {
		if (!write_mux_packet(pipe, &mux_packets.array[i])) {
			obs_log(LOG_WARNING, "failed to write mux packet for replay slot '%s'", slot->name);
			log_muxer_stderr(pipe, slot->name);
			goto cleanup;
		}
	}

	success = true;

cleanup:
	if (pipe) {
		const int code = os_process_pipe_destroy(pipe);
		if (success && code != 0) {
			obs_log(LOG_WARNING, "muxer exited with code %d for replay slot '%s'", code, slot->name);
			success = false;
		}
	}

	release_mux_packet_array(&mux_packets);
	dstr_free(&muxer_settings);
	return success;
}

static void cleanup_save_job(struct save_job *job)
{
	if (!job)
		return;

	release_mux_packet_array(&job->source_packets);
	dstr_free(&job->path);

	if (job->output)
		obs_output_release(job->output);

	bfree(job);
}

static void remember_save_thread(pthread_t thread)
{
	if (!save_threads_mutex_initialized)
		return;

	pthread_mutex_lock(&save_threads_mutex);
	da_push_back(save_threads, &thread);
	pthread_mutex_unlock(&save_threads_mutex);
}

static void *save_replay_slot_thread(void *data)
{
	struct save_job *job = data;

	obs_log(LOG_INFO, "background save started for replay slot '%s' to '%s'", job->slot->name, job->path.array);

	if (write_replay_slot_file(job->output, job->slot, &job->source_packets, job->path.array))
		obs_log(LOG_INFO, "saved replay slot '%s' to '%s'", job->slot->name, job->path.array);
	else
		obs_log(LOG_WARNING, "failed to save replay slot '%s' to '%s'", job->slot->name, job->path.array);

	cleanup_save_job(job);
	return NULL;
}

static void wait_for_save_threads(void)
{
	DARRAY(pthread_t) threads;

	if (!save_threads_mutex_initialized)
		return;

	da_init(threads);

	pthread_mutex_lock(&save_threads_mutex);
	da_move(threads, save_threads);
	pthread_mutex_unlock(&save_threads_mutex);

	for (size_t i = 0; i < threads.num; i++)
		pthread_join(threads.array[i], NULL);

	da_free(threads);
}

static void queue_replay_slot_save(size_t slot_index)
{
	if (slot_index >= replay_slot_count())
		return;

	if (!obs_frontend_replay_buffer_active()) {
		obs_log(LOG_WARNING, "cannot save replay slot because OBS Replay Buffer is not active");
		return;
	}

	if (!replay_slot_is_enabled(slot_index)) {
		obs_log(LOG_WARNING, "cannot save replay slot '%s' because it is disabled", replay_slots[slot_index].name);
		return;
	}

	if (!save_threads_mutex_initialized) {
		obs_log(LOG_WARNING, "cannot save replay slot '%s' because background save tracking is not ready",
			replay_slots[slot_index].name);
		return;
	}

	pthread_mutex_lock(&save_threads_mutex);
	pending_slot_saves[slot_index] = true;
	if (replay_save_request_active) {
		pthread_mutex_unlock(&save_threads_mutex);
		obs_log(LOG_INFO, "merged replay slot '%s' into the active OBS replay save request",
			replay_slots[slot_index].name);
		return;
	}
	replay_save_request_active = true;
	pthread_mutex_unlock(&save_threads_mutex);

	obs_log(LOG_INFO, "requesting OBS replay save for replay slot '%s'", replay_slots[slot_index].name);
	obs_frontend_replay_buffer_save();
}

static void queue_all_replay_slot_saves(void)
{
	size_t queued = 0;

	if (!obs_frontend_replay_buffer_active()) {
		obs_log(LOG_WARNING, "cannot save all replay slots because OBS Replay Buffer is not active");
		return;
	}

	if (!save_threads_mutex_initialized) {
		obs_log(LOG_WARNING, "cannot save all replay slots because background save tracking is not ready");
		return;
	}

	pthread_mutex_lock(&save_threads_mutex);
	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (!replay_slot_is_enabled(i))
			continue;

		pending_slot_saves[i] = true;
		queued++;
	}
	if (queued && replay_save_request_active) {
		pthread_mutex_unlock(&save_threads_mutex);
		obs_log(LOG_INFO, "merged %zu replay slots into the active OBS replay save request", queued);
		return;
	}
	if (queued)
		replay_save_request_active = true;
	pthread_mutex_unlock(&save_threads_mutex);

	if (!queued)
		obs_log(LOG_WARNING, "cannot save all replay slots because every slot is disabled");
	else {
		obs_log(LOG_INFO, "requesting OBS replay save for %zu replay slots", queued);
		obs_frontend_replay_buffer_save();
	}
}

void multi_replay_save_slot(size_t slot_index)
{
	queue_replay_slot_save(slot_index);
}

void multi_replay_save_all(void)
{
	queue_all_replay_slot_saves();
}

bool multi_replay_obs_replay_buffer_active(void)
{
	return obs_frontend_replay_buffer_active();
}

bool multi_replay_output_is_active(void)
{
	return obs_frontend_replay_buffer_active();
}

void multi_replay_toggle_obs_replay_buffer(void)
{
	if (obs_frontend_replay_buffer_active()) {
		obs_frontend_replay_buffer_stop();
		return;
	}

	obs_frontend_replay_buffer_start();
}

static void log_master_buffer_summary(struct multi_replay_output *context, const char *label)
{
	size_t packet_count = 0;
	uint64_t bytes = 0;
	uint64_t trimmed = 0;
	double span_sec = 0.0;

	pthread_mutex_lock(&context->packet_mutex);

	packet_count = context->packet_buffer.num;
	bytes = context->buffered_bytes;
	trimmed = context->trimmed_packets;
	if (context->has_packets)
		span_sec = (double)(context->latest_dts_usec - context->oldest_dts_usec) / (double)USEC_PER_SEC;

	pthread_mutex_unlock(&context->packet_mutex);

	obs_log(LOG_INFO, "%s master_buffer_packets=%zu bytes=%llu span=%.2f sec trimmed=%llu", label, packet_count,
		(unsigned long long)bytes, span_sec, (unsigned long long)trimmed);
}

static const char *multi_replay_output_get_name(void *type_data)
{
	UNUSED_PARAMETER(type_data);

	return "Multi Replay Buffer";
}

static void *multi_replay_output_create(obs_data_t *settings, obs_output_t *output)
{
	UNUSED_PARAMETER(settings);

	struct multi_replay_output *context = bzalloc(sizeof(*context));
	context->output = output;
	da_init(context->packet_buffer);

	if (pthread_mutex_init(&context->packet_mutex, NULL) != 0) {
		obs_log(LOG_ERROR, "multi replay output failed to create packet buffer mutex");
		da_free(context->packet_buffer);
		bfree(context);
		return NULL;
	}

	context->packet_mutex_initialized = true;

	obs_log(LOG_INFO, "multi replay output created");

	return context;
}

static void multi_replay_output_destroy(void *data)
{
	struct multi_replay_output *context = data;

	clear_packet_buffer(context);
	if (context->packet_mutex_initialized)
		pthread_mutex_destroy(&context->packet_mutex);

	obs_log(LOG_INFO, "multi replay output destroyed");

	bfree(context);
}

static bool multi_replay_output_start(void *data)
{
	struct multi_replay_output *context = data;

	obs_log(LOG_INFO, "multi replay output start requested");

	if (!obs_output_can_begin_data_capture(context->output, 0)) {
		obs_log(LOG_WARNING, "multi replay output cannot begin data capture");
		return false;
	}

	if (!obs_output_initialize_encoders(context->output, 0)) {
		obs_log(LOG_WARNING, "multi replay output failed to initialize encoders");
		return false;
	}

	if (!obs_output_begin_data_capture(context->output, 0)) {
		obs_log(LOG_WARNING, "multi replay output failed to begin data capture");
		return false;
	}

	clear_packet_buffer(context);

	context->active = true;
	context->video_packets = 0;

	for (size_t i = 0; i < MAX_OUTPUT_AUDIO_ENCODERS; i++)
		context->audio_packets[i] = 0;

	obs_log(LOG_INFO, "multi replay output started");

	return true;
}

static void multi_replay_output_stop(void *data, uint64_t ts)
{
	struct multi_replay_output *context = data;

	UNUSED_PARAMETER(ts);

	if (!context->active) {
		obs_log(LOG_INFO, "multi replay output stop ignored because it is already stopped");
		return;
	}

	obs_log(LOG_INFO, "multi replay output stop requested");

	context->active = false;
	obs_output_end_data_capture(context->output);

	obs_log(LOG_INFO, "multi replay output stopped: video=%llu",
		(unsigned long long)context->video_packets);
	log_audio_counts("multi replay output stopped:", context->audio_packets);
	log_master_buffer_summary(context, "multi replay output stopped:");
}

static void multi_replay_output_data(void *data, struct encoder_packet *packet)
{
	struct multi_replay_output *context = data;

	if (!packet)
		return;

	if (packet->type == OBS_ENCODER_VIDEO) {
		context->video_packets++;
	} else if (packet->track_idx < MAX_OUTPUT_AUDIO_ENCODERS) {
		context->audio_packets[packet->track_idx]++;
	}

	store_packet_in_buffer(context, packet);
}

static struct obs_output_info multi_replay_output_info = {
	.id = MULTI_REPLAY_OUTPUT_ID,
	.flags = OBS_OUTPUT_AV | OBS_OUTPUT_ENCODED | OBS_OUTPUT_MULTI_TRACK | OBS_OUTPUT_CAN_PAUSE,
	.get_name = multi_replay_output_get_name,
	.create = multi_replay_output_create,
	.destroy = multi_replay_output_destroy,
	.start = multi_replay_output_start,
	.stop = multi_replay_output_stop,
	.encoded_packet = multi_replay_output_data,
};

static const char *test_output_get_name(void *type_data)
{
	UNUSED_PARAMETER(type_data);

	return "Multi Replay Buffer Test Output";
}

static void *test_output_create(obs_data_t *settings, obs_output_t *output)
{
	UNUSED_PARAMETER(settings);

	struct test_output *context = bzalloc(sizeof(*context));
	context->output = output;

	obs_log(LOG_INFO, "test output created");

	return context;
}

static void test_output_destroy(void *data)
{
	struct test_output *context = data;

	obs_log(LOG_INFO, "test output destroyed");

	bfree(context);
}

static bool test_output_start(void *data)
{
	struct test_output *context = data;

	obs_log(LOG_INFO, "test output start requested");

	if (!obs_output_can_begin_data_capture(context->output, 0)) {
		obs_log(LOG_WARNING, "test output cannot begin data capture");
		return false;
	}

	if (!obs_output_begin_data_capture(context->output, 0)) {
		obs_log(LOG_WARNING, "test output failed to begin data capture");
		return false;
	}

	obs_log(LOG_INFO, "test output started");

	return true;
}

static void test_output_stop(void *data, uint64_t ts)
{
	struct test_output *context = data;

	UNUSED_PARAMETER(ts);

	obs_log(LOG_INFO, "test output stop requested");

	obs_output_end_data_capture(context->output);

	obs_log(LOG_INFO, "test output stopped");
}

static struct obs_output_info test_output_info = {
	.id = TEST_OUTPUT_ID,
	.flags = 0,
	.get_name = test_output_get_name,
	.create = test_output_create,
	.destroy = test_output_destroy,
	.start = test_output_start,
	.stop = test_output_stop,
};

static bool start_multi_replay_output_from_replay_buffer(void)
{
	if (multi_replay_output && obs_output_active(multi_replay_output)) {
		obs_log(LOG_INFO, "multi replay buffer skeleton is already active");
		return true;
	}

	release_multi_replay_output();

	obs_output_t *replay_output = obs_frontend_get_replay_buffer_output();
	if (!replay_output) {
		obs_log(LOG_WARNING,
			"multi replay buffer skeleton cannot start because OBS replay buffer output does not exist");
		return false;
	}

	multi_replay_output = obs_output_create(MULTI_REPLAY_OUTPUT_ID, "Multi Replay Buffer", NULL, NULL);
	if (!multi_replay_output) {
		obs_log(LOG_ERROR, "failed to create multi replay buffer skeleton output");
		obs_output_release(replay_output);
		return false;
	}

	copy_replay_buffer_encoders(multi_replay_output, replay_output);
	obs_output_release(replay_output);

	if (obs_output_start(multi_replay_output)) {
		obs_log(LOG_INFO, "multi replay buffer skeleton started");
		return true;
	}

	const char *error = obs_output_get_last_error(multi_replay_output);
	obs_log(LOG_WARNING, "multi replay buffer skeleton failed to start%s%s",
		error ? ": " : "", error ? error : "");
	release_multi_replay_output();
	return false;
}

static void replay_packet_logger(obs_output_t *output, struct encoder_packet *pkt, struct encoder_packet_time *pkt_time,
				 void *param)
{
	UNUSED_PARAMETER(output);
	UNUSED_PARAMETER(pkt_time);
	UNUSED_PARAMETER(param);

	if (!pkt)
		return;

	if (pkt->type == OBS_ENCODER_VIDEO) {
		packet_logger_video_packets++;
	} else if (pkt->track_idx < MAX_OUTPUT_AUDIO_ENCODERS) {
		packet_logger_audio_packets[pkt->track_idx]++;
	}

	if (packet_logger_packets_logged < PACKET_LOG_LIMIT) {
		const char *keyframe = pkt->keyframe ? "yes" : "no";

		obs_log(LOG_INFO,
			"packet logger: type=%s track=%zu keyframe=%s dts_usec=%lld pts=%lld dts=%lld size=%zu",
			packet_type_name(pkt), pkt->track_idx, keyframe, (long long)pkt->dts_usec, (long long)pkt->pts,
			(long long)pkt->dts, pkt->size);

		packet_logger_packets_logged++;

		if (packet_logger_packets_logged == PACKET_LOG_LIMIT)
			obs_log(LOG_INFO, "packet logger: packet log limit reached");
	}
}

static void detach_replay_packet_logger(void)
{
	if (!packet_logger_output)
		return;

	obs_output_remove_packet_callback(packet_logger_output, replay_packet_logger, NULL);

	obs_log(LOG_INFO,
		"packet logger detached: video=%llu", (unsigned long long)packet_logger_video_packets);
	log_audio_counts("packet logger detached:", packet_logger_audio_packets);

	obs_output_release(packet_logger_output);
	packet_logger_output = NULL;
}

static void toggle_packet_logger_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	if (packet_logger_output) {
		detach_replay_packet_logger();
		return;
	}

	obs_output_t *output = obs_frontend_get_replay_buffer_output();
	if (!output) {
		obs_log(LOG_WARNING, "packet logger could not attach because no replay buffer output exists");
		return;
	}

	packet_logger_output = output;
	packet_logger_packets_logged = 0;
	packet_logger_video_packets = 0;

	for (size_t i = 0; i < MAX_OUTPUT_AUDIO_ENCODERS; i++)
		packet_logger_audio_packets[i] = 0;

	obs_output_add_packet_callback(packet_logger_output, replay_packet_logger, NULL);

	obs_log(LOG_INFO, "packet logger attached to replay buffer output '%s' (active=%s)",
		obs_output_get_name(packet_logger_output),
		obs_output_active(packet_logger_output) ? "yes" : "no");
}

static void test_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	obs_log(LOG_INFO, "test menu item clicked");

	obs_output_t *output = obs_output_create(TEST_OUTPUT_ID, "Multi Replay Buffer Lifecycle Test", NULL, NULL);
	if (!output) {
		obs_log(LOG_ERROR, "failed to create test output");
		return;
	}

	if (obs_output_start(output)) {
		obs_log(LOG_INFO, "test output start accepted by OBS");
		obs_output_stop(output);

		wait_for_output_to_stop(output);
	} else {
		obs_log(LOG_WARNING, "test output start rejected by OBS");
	}

	obs_output_release(output);
}

static void copy_replay_buffer_encoders(obs_output_t *target_output, obs_output_t *source_output)
{
	obs_encoder_t *video_encoder = obs_output_get_video_encoder(source_output);
	if (video_encoder)
		obs_output_set_video_encoder(target_output, video_encoder);

	for (size_t i = 0; i < MAX_OUTPUT_AUDIO_ENCODERS; i++) {
		obs_encoder_t *audio_encoder = obs_output_get_audio_encoder(source_output, i);
		if (audio_encoder)
			obs_output_set_audio_encoder(target_output, audio_encoder, i);
	}
}

static void release_multi_replay_output(void)
{
	if (!multi_replay_output)
		return;

	if (obs_output_active(multi_replay_output)) {
		obs_output_stop(multi_replay_output);
		wait_for_output_to_stop(multi_replay_output);
	}

	obs_output_release(multi_replay_output);
	multi_replay_output = NULL;
}

static void toggle_multi_replay_buffer_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	obs_log(LOG_INFO, "legacy multi replay output toggle ignored; using OBS Replay Buffer save path");
}

static void save_slot_1_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	queue_replay_slot_save(0);
}

static void save_slot_2_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	queue_replay_slot_save(1);
}

static void save_slot_3_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	queue_replay_slot_save(2);
}

static void save_all_replays_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	queue_all_replay_slot_saves();
}

static void settings_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	multi_replay_show_dock();
}

static void save_slot_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	const size_t *slot_index = data;

	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);

	if (pressed && slot_index)
		queue_replay_slot_save(*slot_index);
}

static void save_all_hotkey_callback(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);

	if (pressed)
		queue_all_replay_slot_saves();
}

static void register_save_hotkeys(void)
{
	save_slot_hotkeys[0] = obs_hotkey_register_frontend("MultiReplayBuffer.SaveSlot1",
							    "Multi Replay Buffer: Save Slot 1",
							    save_slot_hotkey, (void *)&replay_slot_indices[0]);
	save_slot_hotkeys[1] = obs_hotkey_register_frontend("MultiReplayBuffer.SaveSlot2",
							    "Multi Replay Buffer: Save Slot 2",
							    save_slot_hotkey, (void *)&replay_slot_indices[1]);
	save_slot_hotkeys[2] = obs_hotkey_register_frontend("MultiReplayBuffer.SaveSlot3",
							    "Multi Replay Buffer: Save Slot 3",
							    save_slot_hotkey, (void *)&replay_slot_indices[2]);
	save_all_hotkey = obs_hotkey_register_frontend("MultiReplayBuffer.SaveAll",
						       "Multi Replay Buffer: Save all slots",
						       save_all_hotkey_callback, NULL);
}

static void unregister_save_hotkeys(void)
{
	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (save_slot_hotkeys[i] != OBS_INVALID_HOTKEY_ID) {
			obs_hotkey_unregister(save_slot_hotkeys[i]);
			save_slot_hotkeys[i] = OBS_INVALID_HOTKEY_ID;
		}
	}

	if (save_all_hotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(save_all_hotkey);
		save_all_hotkey = OBS_INVALID_HOTKEY_ID;
	}
}

static void handle_replay_buffer_saved(void)
{
	bool slots_to_save[3] = {false, false, false};
	bool any_slots = false;
	char *last_replay = obs_frontend_get_last_replay();

	if (!last_replay || !*last_replay) {
		obs_log(LOG_WARNING, "cannot save replay slots because OBS did not report a replay file path");
		if (save_threads_mutex_initialized) {
			pthread_mutex_lock(&save_threads_mutex);
			replay_save_request_active = false;
			pthread_mutex_unlock(&save_threads_mutex);
		}
		bfree(last_replay);
		return;
	}

	if (save_threads_mutex_initialized)
		pthread_mutex_lock(&save_threads_mutex);

	for (size_t i = 0; i < replay_slot_count(); i++) {
		slots_to_save[i] = pending_slot_saves[i];
		pending_slot_saves[i] = false;
		any_slots = any_slots || slots_to_save[i];
	}
	replay_save_request_active = false;

	if (save_threads_mutex_initialized)
		pthread_mutex_unlock(&save_threads_mutex);

	if (!any_slots) {
		bfree(last_replay);
		return;
	}

	obs_log(LOG_INFO, "OBS replay saved to '%s'; queueing requested replay slot trims", last_replay);

	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (slots_to_save[i])
			queue_replay_slot_trim(last_replay, i);
	}

	bfree(last_replay);
}

static void frontend_event_callback(enum obs_frontend_event event, void *private_data)
{
	UNUSED_PARAMETER(private_data);

	switch (event) {
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		obs_log(LOG_INFO, "OBS replay buffer started; Multi Replay Buffer is ready");
		multi_replay_refresh_dock();
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED:
		handle_replay_buffer_saved();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		load_replay_slot_settings();
		obs_log(LOG_INFO, "multi replay buffer slot settings reloaded for active profile");
		multi_replay_refresh_dock();
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPING:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		obs_log(LOG_INFO, "OBS replay buffer stopped; Multi Replay Buffer is waiting");
		multi_replay_refresh_dock();
		break;
	default:
		break;
	}
}

bool obs_module_load(void)
{
	obs_register_output(&test_output_info);
	da_init(save_threads);
	if (pthread_mutex_init(&replay_slot_settings_mutex, NULL) == 0)
		replay_slot_settings_mutex_initialized = true;
	else
		obs_log(LOG_WARNING, "failed to create replay slot settings mutex");

	load_replay_slot_settings();

	if (pthread_mutex_init(&save_threads_mutex, NULL) == 0)
		save_threads_mutex_initialized = true;
	else
		obs_log(LOG_WARNING, "failed to create background save thread list mutex");

	obs_frontend_add_event_callback(frontend_event_callback, NULL);
	multi_replay_register_dock();
	obs_frontend_add_tools_menu_item("Multi Replay Buffer", settings_menu_item_clicked, NULL);
	register_save_hotkeys();

	obs_log(LOG_INFO, "test output registered");
	obs_log(LOG_INFO, "OBS replay buffer event callback registered");
	obs_log(LOG_INFO, "multi replay buffer dock registered");
	obs_log(LOG_INFO, "multi replay buffer tools menu shortcut registered");
	obs_log(LOG_INFO, "multi replay buffer save hotkeys registered");
	obs_log(LOG_INFO, "multi replay buffer slot states: slot1=%s/%ds slot2=%s/%ds slot3=%s/%ds",
		replay_slot_is_enabled(0) ? "enabled" : "disabled", multi_replay_get_slot_seconds(0),
		replay_slot_is_enabled(1) ? "enabled" : "disabled", multi_replay_get_slot_seconds(1),
		replay_slot_is_enabled(2) ? "enabled" : "disabled", multi_replay_get_slot_seconds(2));
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	unregister_save_hotkeys();
	multi_replay_unregister_dock();
	obs_frontend_remove_event_callback(frontend_event_callback, NULL);
	release_multi_replay_output();
	detach_replay_packet_logger();
	wait_for_save_threads();
	if (save_threads_mutex_initialized) {
		pthread_mutex_destroy(&save_threads_mutex);
		save_threads_mutex_initialized = false;
	}
	if (replay_slot_settings_mutex_initialized) {
		pthread_mutex_destroy(&replay_slot_settings_mutex);
		replay_slot_settings_mutex_initialized = false;
	}
	da_free(save_threads);
	obs_log(LOG_INFO, "plugin unloaded");
}
