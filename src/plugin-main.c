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

struct test_output {
	obs_output_t *output;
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

	obs_log(LOG_INFO, "test output registered");
	obs_log(LOG_INFO, "test tools menu item registered");
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_log(LOG_INFO, "plugin unloaded");
}
