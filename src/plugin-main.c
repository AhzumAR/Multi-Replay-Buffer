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
#include <plugin-support.h>
#include <util/bmem.h>
#include <util/c99defs.h>
#include <util/darray.h>
#include <util/platform.h>
#include <util/threading.h>
#include <string.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define MULTI_REPLAY_OUTPUT_ID "multi_replay_buffer"
#define TEST_OUTPUT_ID "multi_replay_buffer_test_output"
#define PACKET_LOG_LIMIT 24
#define USEC_PER_SEC 1000000LL

struct replay_packet_entry {
	struct encoder_packet packet;
	int64_t dts_usec;
	size_t size;
};

struct replay_slot_config {
	const char *name;
	int seconds;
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
	{"30 seconds", 30},
	{"60 seconds", 60},
	{"120 seconds", 120},
};

static obs_output_t *multi_replay_output;
static obs_output_t *packet_logger_output;
static size_t packet_logger_packets_logged;
static uint64_t packet_logger_video_packets;
static uint64_t packet_logger_audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];

static void copy_replay_buffer_encoders(obs_output_t *target_output, obs_output_t *source_output);
static void release_multi_replay_output(void);
static bool start_multi_replay_output_from_replay_buffer(void);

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

static size_t replay_slot_count(void)
{
	return sizeof(replay_slots) / sizeof(replay_slots[0]);
}

static int max_replay_slot_duration_sec(void)
{
	int max_seconds = 0;

	for (size_t i = 0; i < replay_slot_count(); i++) {
		if (replay_slots[i].seconds > max_seconds)
			max_seconds = replay_slots[i].seconds;
	}

	return max_seconds;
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

	if (!context->has_packets || max_seconds <= 0)
		return;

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

static void log_replay_slot_summary(size_t slot_index)
{
	struct multi_replay_output *context = NULL;
	const struct replay_slot_config *slot = NULL;
	size_t start_index;
	uint64_t bytes = 0;
	size_t video_packets = 0;
	size_t audio_packets = 0;
	int64_t start_dts_usec = 0;
	int64_t end_dts_usec = 0;

	if (slot_index >= replay_slot_count())
		return;

	if (!multi_replay_output || !obs_output_active(multi_replay_output)) {
		obs_log(LOG_WARNING, "cannot save replay slot because Multi Replay Buffer is not active");
		return;
	}

	context = obs_obj_get_data(multi_replay_output);
	if (!context)
		return;

	slot = &replay_slots[slot_index];

	pthread_mutex_lock(&context->packet_mutex);

	start_index = find_replay_slot_start_locked(context, slot->seconds);
	if (start_index == DARRAY_INVALID) {
		pthread_mutex_unlock(&context->packet_mutex);
		obs_log(LOG_WARNING, "replay slot '%s' has no packets buffered yet", slot->name);
		return;
	}

	start_dts_usec = context->packet_buffer.array[start_index].dts_usec;
	end_dts_usec = context->latest_dts_usec;

	for (size_t i = start_index; i < context->packet_buffer.num; i++) {
		struct replay_packet_entry *entry = &context->packet_buffer.array[i];

		bytes += entry->size;
		if (entry->packet.type == OBS_ENCODER_VIDEO)
			video_packets++;
		else
			audio_packets++;
	}

	pthread_mutex_unlock(&context->packet_mutex);

	obs_log(LOG_INFO,
		"replay slot '%s' ready: packets=%zu video=%zu audio=%zu bytes=%llu span=%.2f sec (writer not implemented yet)",
		slot->name, video_packets + audio_packets, video_packets, audio_packets, (unsigned long long)bytes,
		(double)(end_dts_usec - start_dts_usec) / (double)USEC_PER_SEC);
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

	if (multi_replay_output && obs_output_active(multi_replay_output)) {
		obs_log(LOG_INFO, "stopping multi replay buffer skeleton");
		release_multi_replay_output();
		return;
	}

	if (!obs_frontend_replay_buffer_active()) {
		obs_log(LOG_WARNING,
			"start OBS Replay Buffer first; multi replay buffer skeleton follows the normal OBS replay buffer");
		return;
	}

	start_multi_replay_output_from_replay_buffer();
}

static void save_30_second_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	log_replay_slot_summary(0);
}

static void save_60_second_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	log_replay_slot_summary(1);
}

static void save_120_second_replay_menu_item_clicked(void *private_data)
{
	UNUSED_PARAMETER(private_data);

	log_replay_slot_summary(2);
}

static void frontend_event_callback(enum obs_frontend_event event, void *private_data)
{
	UNUSED_PARAMETER(private_data);

	switch (event) {
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		obs_log(LOG_INFO, "OBS replay buffer started; starting multi replay buffer skeleton");
		start_multi_replay_output_from_replay_buffer();
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPING:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		if (multi_replay_output) {
			obs_log(LOG_INFO, "OBS replay buffer stopped; stopping multi replay buffer skeleton");
			release_multi_replay_output();
		}
		break;
	default:
		break;
	}
}

bool obs_module_load(void)
{
	obs_register_output(&multi_replay_output_info);
	obs_register_output(&test_output_info);
	obs_frontend_add_event_callback(frontend_event_callback, NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Start/Stop", toggle_multi_replay_buffer_menu_item_clicked,
					 NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Save 30s", save_30_second_replay_menu_item_clicked,
					 NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Save 60s", save_60_second_replay_menu_item_clicked,
					 NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Save 120s", save_120_second_replay_menu_item_clicked,
					 NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Test", test_menu_item_clicked, NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Toggle Packet Logger", toggle_packet_logger_menu_item_clicked,
					 NULL);

	obs_log(LOG_INFO, "multi replay output registered");
	obs_log(LOG_INFO, "test output registered");
	obs_log(LOG_INFO, "OBS replay buffer event callback registered");
	obs_log(LOG_INFO, "multi replay buffer tools menu item registered");
	obs_log(LOG_INFO, "multi replay buffer save slot menu items registered");
	obs_log(LOG_INFO, "test tools menu item registered");
	obs_log(LOG_INFO, "packet logger tools menu item registered");
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontend_event_callback, NULL);
	release_multi_replay_output();
	detach_replay_packet_logger();
	obs_log(LOG_INFO, "plugin unloaded");
}
