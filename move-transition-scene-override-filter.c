#include "move-transition.h"
#include <obs-module.h>
#include <stdio.h>

/*
 * Scene filter that overrides, per scene item, the position a source appears
 * from (move in) and disappears to (move out) during a move transition.
 *
 * Settings are keyed by scene item id so renaming a source keeps its values:
 *   item_<id>_in      bool  override appearing position
 *   item_<id>_in_x    float
 *   item_<id>_in_y    float
 *   item_<id>_out     bool  override disappearing position
 *   item_<id>_out_x   float
 *   item_<id>_out_y   float
 */

struct scene_override_filter {
	obs_source_t *source;
};

static void *scene_override_filter_create(obs_data_t *settings, obs_source_t *source)
{
	UNUSED_PARAMETER(settings);
	struct scene_override_filter *filter = bzalloc(sizeof(struct scene_override_filter));
	filter->source = source;
	return filter;
}

static void scene_override_filter_destroy(void *data)
{
	bfree(data);
}

static const char *scene_override_filter_get_name(void *type_data)
{
	UNUSED_PARAMETER(type_data);
	return obs_module_text("MoveTransitionSceneOverrideFilter");
}

static void scene_override_key(char *buf, size_t size, int64_t id, const char *dir, const char *suffix)
{
	snprintf(buf, size, "item_%lld_%s%s", (long long)id, dir, suffix);
}

static bool scene_override_get_current_position(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	struct scene_override_filter *filter = data;
	const char *name = obs_property_name(property);
	long long id = 0;
	char dir[4] = {0};
	if (!name || sscanf(name, "item_%lld_%3[a-z]", &id, dir) != 2)
		return false;
	if (strcmp(dir, "in") != 0 && strcmp(dir, "out") != 0)
		return false;

	obs_scene_t *scene = obs_scene_from_source(obs_filter_get_parent(filter->source));
	if (!scene)
		return false;
	obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
	if (!item)
		return false;

	struct vec2 pos;
	obs_sceneitem_get_pos(item, &pos);

	obs_data_t *settings = obs_source_get_settings(filter->source);
	char key[64];
	scene_override_key(key, sizeof(key), id, dir, "");
	obs_data_set_bool(settings, key, true);
	scene_override_key(key, sizeof(key), id, dir, "_x");
	obs_data_set_double(settings, key, pos.x);
	scene_override_key(key, sizeof(key), id, dir, "_y");
	obs_data_set_double(settings, key, pos.y);
	obs_source_update(filter->source, settings);
	obs_data_release(settings);
	return true;
}

static void scene_override_add_direction(obs_properties_t *item_group, int64_t id, const char *dir, const char *label)
{
	char key[64];
	obs_properties_t *group = obs_properties_create();

	scene_override_key(key, sizeof(key), id, dir, "_x");
	obs_property_t *p = obs_properties_add_float(group, key, "X", -100000.0, 100000.0, 1.0);
	obs_property_float_set_suffix(p, " px");
	scene_override_key(key, sizeof(key), id, dir, "_y");
	p = obs_properties_add_float(group, key, "Y", -100000.0, 100000.0, 1.0);
	obs_property_float_set_suffix(p, " px");

	scene_override_key(key, sizeof(key), id, dir, "_get");
	obs_properties_add_button(group, key, obs_module_text("GetCurrentPosition"), scene_override_get_current_position);

	scene_override_key(key, sizeof(key), id, dir, "");
	obs_properties_add_group(item_group, key, obs_module_text(label), OBS_GROUP_CHECKABLE, group);
}

static bool scene_override_add_item(obs_scene_t *scene, obs_sceneitem_t *item, void *data)
{
	UNUSED_PARAMETER(scene);
	obs_properties_t *ppts = data;
	obs_source_t *source = obs_sceneitem_get_source(item);
	const char *name = obs_source_get_name(source);
	int64_t id = obs_sceneitem_get_id(item);

	obs_properties_t *item_group = obs_properties_create();
	scene_override_add_direction(item_group, id, "in", "AppearingPosition");
	scene_override_add_direction(item_group, id, "out", "DisappearingPosition");

	char key[64];
	snprintf(key, sizeof(key), "item_%lld", (long long)id);
	obs_properties_add_group(ppts, key, name && strlen(name) ? name : key, OBS_GROUP_NORMAL, item_group);
	return true;
}

static obs_properties_t *scene_override_filter_properties(void *data)
{
	struct scene_override_filter *filter = data;
	obs_properties_t *ppts = obs_properties_create();
	obs_properties_set_param(ppts, filter, NULL);

	obs_scene_t *scene = obs_scene_from_source(obs_filter_get_parent(filter->source));
	if (!scene) {
		obs_properties_add_text(ppts, "scenes_only", obs_module_text("ScenesOnlyFilter"), OBS_TEXT_INFO);
	} else {
		obs_properties_add_text(ppts, "scene_override_info", obs_module_text("SceneOverrideInfo"), OBS_TEXT_INFO);
		obs_scene_enum_items(scene, scene_override_add_item, ppts);
	}
	obs_properties_add_text(ppts, "plugin_info", PLUGIN_INFO, OBS_TEXT_INFO);
	return ppts;
}

static void scene_override_filter_video_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	struct scene_override_filter *filter = data;
	obs_source_skip_video_filter(filter->source);
}

struct scene_override_lookup {
	int64_t id;
	const char *dir;
	bool found;
	struct vec2 pos;
};

static void scene_override_lookup_filter(obs_source_t *parent, obs_source_t *child, void *param)
{
	UNUSED_PARAMETER(parent);
	struct scene_override_lookup *lookup = param;
	if (lookup->found || !obs_source_enabled(child))
		return;
	if (strcmp(obs_source_get_unversioned_id(child), MOVE_TRANSITION_SCENE_OVERRIDE_FILTER_ID) != 0)
		return;
	obs_data_t *settings = obs_source_get_settings(child);
	if (!settings)
		return;
	char key[64];
	scene_override_key(key, sizeof(key), lookup->id, lookup->dir, "");
	if (obs_data_get_bool(settings, key)) {
		lookup->found = true;
		scene_override_key(key, sizeof(key), lookup->id, lookup->dir, "_x");
		lookup->pos.x = (float)obs_data_get_double(settings, key);
		scene_override_key(key, sizeof(key), lookup->id, lookup->dir, "_y");
		lookup->pos.y = (float)obs_data_get_double(settings, key);
	}
	obs_data_release(settings);
}

bool get_scene_override_position(obs_sceneitem_t *item, bool appearing, struct vec2 *pos)
{
	if (!item || !pos)
		return false;
	obs_scene_t *scene = obs_sceneitem_get_scene(item);
	if (!scene)
		return false;
	struct scene_override_lookup lookup = {
		.id = obs_sceneitem_get_id(item),
		.dir = appearing ? "in" : "out",
		.found = false,
	};
	obs_source_enum_filters(obs_scene_get_source(scene), scene_override_lookup_filter, &lookup);
	if (lookup.found)
		*pos = lookup.pos;
	return lookup.found;
}

struct obs_source_info move_transition_scene_override_filter = {
	.id = MOVE_TRANSITION_SCENE_OVERRIDE_FILTER_ID,
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = scene_override_filter_get_name,
	.create = scene_override_filter_create,
	.destroy = scene_override_filter_destroy,
	.get_properties = scene_override_filter_properties,
	.video_render = scene_override_filter_video_render,
};
