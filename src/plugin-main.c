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

#define TEST_OUTPUT_ID "multi_replay_buffer_test_output"
#define PACKET_LOG_LIMIT 24

struct test_output {
	obs_output_t *output;
};

static obs_output_t *packet_logger_output;
static size_t packet_logger_packets_logged;
static uint64_t packet_logger_video_packets;
static uint64_t packet_logger_audio_packets[MAX_OUTPUT_AUDIO_ENCODERS];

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
		const char *type = pkt->type == OBS_ENCODER_VIDEO ? "video" : "audio";
		const char *keyframe = pkt->keyframe ? "yes" : "no";

		obs_log(LOG_INFO,
			"packet logger: type=%s track=%zu keyframe=%s dts_usec=%lld pts=%lld dts=%lld size=%zu",
			type, pkt->track_idx, keyframe, (long long)pkt->dts_usec, (long long)pkt->pts,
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
		"packet logger detached: video=%llu audio_tracks=[%llu,%llu,%llu,%llu,%llu,%llu]",
		(unsigned long long)packet_logger_video_packets,
		(unsigned long long)packet_logger_audio_packets[0],
		(unsigned long long)packet_logger_audio_packets[1],
		(unsigned long long)packet_logger_audio_packets[2],
		(unsigned long long)packet_logger_audio_packets[3],
		(unsigned long long)packet_logger_audio_packets[4],
		(unsigned long long)packet_logger_audio_packets[5]);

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

		for (int i = 0; i < 100 && obs_output_active(output); i++)
			os_sleep_ms(10);
	} else {
		obs_log(LOG_WARNING, "test output start rejected by OBS");
	}

	obs_output_release(output);
}

bool obs_module_load(void)
{
	obs_register_output(&test_output_info);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Test", test_menu_item_clicked, NULL);
	obs_frontend_add_tools_menu_item("Multi Replay Buffer Toggle Packet Logger", toggle_packet_logger_menu_item_clicked,
					 NULL);

	obs_log(LOG_INFO, "test output registered");
	obs_log(LOG_INFO, "test tools menu item registered");
	obs_log(LOG_INFO, "packet logger tools menu item registered");
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	detach_replay_packet_logger();
	obs_log(LOG_INFO, "plugin unloaded");
}
