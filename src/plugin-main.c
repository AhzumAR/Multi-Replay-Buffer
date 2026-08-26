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
#include <util/platform.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define MULTI_REPLAY_OUTPUT_ID "multi_replay_buffer"
#define TEST_OUTPUT_ID "multi_replay_buffer_test_output"
#define PACKET_LOG_LIMIT 24
#define MULTI_REPLAY_PACKET_LOG_LIMIT 24

struct test_output {
	obs_output_t *output;
};

struct multi_replay_output {
	obs_output_t *output;
	bool active;
	size_t packets_logged;
	uint64_t video_packets;
	uint64_t audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];
};

static obs_output_t *multi_replay_output;
static obs_output_t *packet_logger_output;
static size_t packet_logger_packets_logged;
static uint64_t packet_logger_video_packets;
static uint64_t packet_logger_audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];

static void copy_replay_buffer_encoders(obs_output_t *target_output, obs_output_t *source_output);
static void release_multi_replay_output(void);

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

	obs_log(LOG_INFO, "multi replay output created");

	return context;
}

static void multi_replay_output_destroy(void *data)
{
	struct multi_replay_output *context = data;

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

	context->active = true;
	context->packets_logged = 0;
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

	if (context->packets_logged < MULTI_REPLAY_PACKET_LOG_LIMIT) {
		obs_log(LOG_INFO,
			"multi replay packet: type=%s track=%zu keyframe=%s dts_usec=%lld pts=%lld dts=%lld size=%zu",
			packet_type_name(packet), packet->track_idx, packet->keyframe ? "yes" : "no",
			(long long)packet->dts_usec, (long long)packet->pts, (long long)packet->dts,
			packet->size);

		context->packets_logged++;

		if (context->packets_logged == MULTI_REPLAY_PACKET_LOG_LIMIT)
			obs_log(LOG_INFO, "multi replay packet log limit reached");
	}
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
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Test", test_menu_item_clicked, NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Toggle Packet Logger", toggle_packet_logger_menu_item_clicked,
					 NULL);

	obs_log(LOG_INFO, "multi replay output registered");
	obs_log(LOG_INFO, "test output registered");
	obs_log(LOG_INFO, "OBS replay buffer event callback registered");
	obs_log(LOG_INFO, "multi replay buffer tools menu item registered");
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
