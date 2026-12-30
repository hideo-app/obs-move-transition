#include "move-transition.h"
#include <obs-module.h>
#include <graphics/matrix4.h>
#include <graphics/vec3.h>
#include <stdio.h>

/*
 * Scene filter that overrides, for chosen scene items, the position a source
 * appears from (move in) and disappears to (move out) during a move transition.
 *
 * The sources are a list edited with + / - buttons. Entries are numbered from 1:
 *   entry_count         int    number of entries in use
 *   entry_<n>_source    int    scene item id (0 = none), kept across renames
 *   entry_<n>_in        bool   override appearing position
 *   entry_<n>_in_x/_y   float
 *   entry_<n>_out       bool   override disappearing position
 *   entry_<n>_out_x/_y  float
 *   entry_<n>_<dir>_zoom_on  bool   override zoom (dir = in / out)
 *   entry_<n>_<dir>_zoom     float  zoom percentage, like the transition's Zoom (default 100)
 *   entry_<n>_<dir>_transition_on  bool    override the transition (fade)
 *   entry_<n>_<dir>_transition     string  transition name, "None" = no transition (default)
 */

#define MAX_ENTRIES 32
#define S_ENTRY_COUNT "entry_count"
#define S_ENTRY_ADD "entry_add"

struct scene_override_filter {
	obs_source_t *source;
};

static const char *directions[] = {"in", "out"};

static void entry_key(char *buf, size_t size, long long idx, const char *suffix)
{
	snprintf(buf, size, "entry_%lld%s", idx, suffix);
}

static void entry_dir_key(char *buf, size_t size, long long idx, const char *dir, const char *suffix)
{
	snprintf(buf, size, "entry_%lld_%s%s", idx, dir, suffix);
}

/* Per-direction keys of an entry, by type. */
static const char *dir_bool_suffixes[] = {"", "_zoom_on", "_transition_on"};
static const char *dir_double_suffixes[] = {"_x", "_y", "_zoom"};
static const char *dir_string_suffixes[] = {"_transition"};

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static void entry_copy(obs_data_t *settings, long long to, long long from)
{
	char kt[64], kf[64];
	entry_key(kt, sizeof(kt), to, "_source");
	entry_key(kf, sizeof(kf), from, "_source");
	obs_data_set_int(settings, kt, obs_data_get_int(settings, kf));
	for (size_t d = 0; d < 2; d++) {
		for (size_t s = 0; s < sizeof(dir_bool_suffixes) / sizeof(dir_bool_suffixes[0]); s++) {
			entry_dir_key(kt, sizeof(kt), to, directions[d], dir_bool_suffixes[s]);
			entry_dir_key(kf, sizeof(kf), from, directions[d], dir_bool_suffixes[s]);
			obs_data_set_bool(settings, kt, obs_data_get_bool(settings, kf));
		}
		for (size_t s = 0; s < ARRAY_LEN(dir_double_suffixes); s++) {
			entry_dir_key(kt, sizeof(kt), to, directions[d], dir_double_suffixes[s]);
			entry_dir_key(kf, sizeof(kf), from, directions[d], dir_double_suffixes[s]);
			obs_data_set_double(settings, kt, obs_data_get_double(settings, kf));
		}
		for (size_t s = 0; s < ARRAY_LEN(dir_string_suffixes); s++) {
			entry_dir_key(kt, sizeof(kt), to, directions[d], dir_string_suffixes[s]);
			entry_dir_key(kf, sizeof(kf), from, directions[d], dir_string_suffixes[s]);
			obs_data_set_string(settings, kt, obs_data_get_string(settings, kf));
		}
	}
}

static void entry_clear(obs_data_t *settings, long long idx)
{
	char key[64];
	entry_key(key, sizeof(key), idx, "_source");
	obs_data_erase(settings, key);
	for (size_t d = 0; d < 2; d++) {
		for (size_t s = 0; s < sizeof(dir_bool_suffixes) / sizeof(dir_bool_suffixes[0]); s++) {
			entry_dir_key(key, sizeof(key), idx, directions[d], dir_bool_suffixes[s]);
			obs_data_erase(settings, key);
		}
		for (size_t s = 0; s < ARRAY_LEN(dir_double_suffixes); s++) {
			entry_dir_key(key, sizeof(key), idx, directions[d], dir_double_suffixes[s]);
			obs_data_erase(settings, key);
		}
		for (size_t s = 0; s < ARRAY_LEN(dir_string_suffixes); s++) {
			entry_dir_key(key, sizeof(key), idx, directions[d], dir_string_suffixes[s]);
			obs_data_erase(settings, key);
		}
	}
}

static long long entry_count(obs_data_t *settings)
{
	long long count = obs_data_get_int(settings, S_ENTRY_COUNT);
	if (count < 0)
		return 0;
	if (count > MAX_ENTRIES)
		return MAX_ENTRIES;
	return count;
}

/* Settings of the first version stored one set of keys per scene item:
 * item_<id>_in, item_<id>_in_x, ... Convert them to entries once. */
static void scene_override_migrate(obs_data_t *settings)
{
	if (obs_data_has_user_value(settings, S_ENTRY_COUNT))
		return;

	/* Collect first: settings must not change while iterating them. */
	struct {
		long long id;
		bool out;
	} found[MAX_ENTRIES * 2];
	size_t found_num = 0;
	for (obs_data_item_t *it = obs_data_first(settings); it; obs_data_item_next(&it)) {
		const char *name = obs_data_item_get_name(it);
		long long id = 0;
		char dir[4] = {0};
		int end = 0;
		if (!name || sscanf(name, "item_%lld_%3[a-z]%n", &id, dir, &end) != 2 || name[end] != '\0')
			continue;
		if (strcmp(dir, "in") != 0 && strcmp(dir, "out") != 0)
			continue;
		if (!obs_data_item_get_bool(it) || found_num >= MAX_ENTRIES * 2)
			continue;
		found[found_num].id = id;
		found[found_num].out = strcmp(dir, "out") == 0;
		found_num++;
	}

	long long count = 0;
	for (size_t f = 0; f < found_num; f++) {
		long long id = found[f].id;
		const char *dir = found[f].out ? "out" : "in";
		char key[64];
		long long idx = 0;
		for (long long i = 1; i <= count; i++) {
			entry_key(key, sizeof(key), i, "_source");
			if (obs_data_get_int(settings, key) == id) {
				idx = i;
				break;
			}
		}
		if (!idx) {
			if (count >= MAX_ENTRIES)
				continue;
			idx = ++count;
			entry_key(key, sizeof(key), idx, "_source");
			obs_data_set_int(settings, key, id);
		}
		char old_key[64];
		entry_dir_key(key, sizeof(key), idx, dir, "");
		obs_data_set_bool(settings, key, true);
		snprintf(old_key, sizeof(old_key), "item_%lld_%s_x", id, dir);
		entry_dir_key(key, sizeof(key), idx, dir, "_x");
		obs_data_set_double(settings, key, obs_data_get_double(settings, old_key));
		snprintf(old_key, sizeof(old_key), "item_%lld_%s_y", id, dir);
		entry_dir_key(key, sizeof(key), idx, dir, "_y");
		obs_data_set_double(settings, key, obs_data_get_double(settings, old_key));
	}
	if (count)
		obs_data_set_int(settings, S_ENTRY_COUNT, count);
}

static void *scene_override_filter_create(obs_data_t *settings, obs_source_t *source)
{
	struct scene_override_filter *filter = bzalloc(sizeof(struct scene_override_filter));
	filter->source = source;
	scene_override_migrate(settings);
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

static obs_scene_t *scene_override_get_scene(struct scene_override_filter *filter)
{
	return obs_scene_from_source(obs_filter_get_parent(filter->source));
}

/* Group title: the name of the chosen source, or "Source <n>". */
static void scene_override_update_label(obs_properties_t *props, obs_data_t *settings, obs_scene_t *scene, long long idx)
{
	char key[64];
	entry_key(key, sizeof(key), idx, "");
	obs_property_t *group = obs_properties_get(props, key);
	if (!group)
		return;
	entry_key(key, sizeof(key), idx, "_source");
	long long id = obs_data_get_int(settings, key);
	obs_sceneitem_t *item = (scene && id) ? obs_scene_find_sceneitem_by_id(scene, id) : NULL;
	const char *name = item ? obs_source_get_name(obs_sceneitem_get_source(item)) : NULL;
	if (name && strlen(name)) {
		obs_property_set_description(group, name);
	} else {
		char label[128];
		snprintf(label, sizeof(label), "%s %lld", obs_module_text("Source"), idx);
		obs_property_set_description(group, label);
	}
}

static void scene_override_update_entries(obs_properties_t *props, obs_data_t *settings, obs_scene_t *scene)
{
	long long count = entry_count(settings);
	char key[64];
	for (long long i = 1; i <= MAX_ENTRIES; i++) {
		entry_key(key, sizeof(key), i, "");
		obs_property_set_visible(obs_properties_get(props, key), i <= count);
		if (i <= count)
			scene_override_update_label(props, settings, scene, i);
	}
	obs_property_set_enabled(obs_properties_get(props, S_ENTRY_ADD), count < MAX_ENTRIES);
}

static bool scene_override_add_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(property);
	struct scene_override_filter *filter = data;
	obs_data_t *settings = obs_source_get_settings(filter->source);
	long long count = entry_count(settings);
	if (count < MAX_ENTRIES) {
		count++;
		entry_clear(settings, count);
		obs_data_set_int(settings, S_ENTRY_COUNT, count);
	}
	scene_override_update_entries(props, settings, scene_override_get_scene(filter));
	obs_data_release(settings);
	return true;
}

static bool scene_override_remove_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	struct scene_override_filter *filter = data;
	long long idx = 0;
	if (sscanf(obs_property_name(property), "entry_%lld_remove", &idx) != 1 || idx < 1)
		return false;
	obs_data_t *settings = obs_source_get_settings(filter->source);
	long long count = entry_count(settings);
	if (idx <= count) {
		for (long long i = idx; i < count; i++)
			entry_copy(settings, i, i + 1);
		entry_clear(settings, count);
		obs_data_set_int(settings, S_ENTRY_COUNT, count - 1);
	}
	scene_override_update_entries(props, settings, scene_override_get_scene(filter));
	obs_data_release(settings);
	return true;
}

/* Resolve the entry of a per-direction button (entry_<n>_<dir>_...): its index,
 * direction and the scene item it points to. */
static obs_sceneitem_t *scene_override_button_item(struct scene_override_filter *filter, obs_property_t *property,
						   long long *idx, char dir[4])
{
	if (sscanf(obs_property_name(property), "entry_%lld_%3[a-z]", idx, dir) != 2)
		return NULL;
	if (strcmp(dir, "in") != 0 && strcmp(dir, "out") != 0)
		return NULL;
	obs_scene_t *scene = scene_override_get_scene(filter);
	if (!scene)
		return NULL;
	obs_data_t *settings = obs_source_get_settings(filter->source);
	char key[64];
	entry_key(key, sizeof(key), *idx, "_source");
	long long id = obs_data_get_int(settings, key);
	obs_data_release(settings);
	return id ? obs_scene_find_sceneitem_by_id(scene, id) : NULL;
}

static void scene_override_set_position(struct scene_override_filter *filter, long long idx, const char *dir,
					const struct vec2 *pos)
{
	obs_data_t *settings = obs_source_get_settings(filter->source);
	char key[64];
	entry_dir_key(key, sizeof(key), idx, dir, "");
	obs_data_set_bool(settings, key, true);
	entry_dir_key(key, sizeof(key), idx, dir, "_x");
	obs_data_set_double(settings, key, pos->x);
	entry_dir_key(key, sizeof(key), idx, dir, "_y");
	obs_data_set_double(settings, key, pos->y);
	obs_data_release(settings);
}

static bool scene_override_get_current_position(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	struct scene_override_filter *filter = data;
	long long idx = 0;
	char dir[4] = {0};
	obs_sceneitem_t *item = scene_override_button_item(filter, property, &idx, dir);
	if (!item)
		return false;
	struct vec2 pos;
	obs_sceneitem_get_pos(item, &pos);
	scene_override_set_position(filter, idx, dir, &pos);
	return true;
}

/* Position that puts the whole source just outside the canvas past the edge in
 * the button name (entry_<n>_<dir>_outside_<left|right|top|bottom>), keeping
 * the other coordinate. Uses the box the item covers on the canvas, so scale,
 * rotation, crop and bounds count. */
static bool scene_override_outside_position(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	struct scene_override_filter *filter = data;
	long long idx = 0;
	char dir[4] = {0};
	obs_sceneitem_t *item = scene_override_button_item(filter, property, &idx, dir);
	if (!item)
		return false;

	obs_source_t *scene_source = obs_scene_get_source(obs_sceneitem_get_scene(item));
	float canvas_cx = (float)obs_source_get_width(scene_source);
	float canvas_cy = (float)obs_source_get_height(scene_source);
	if (canvas_cx <= 0.0f || canvas_cy <= 0.0f) {
		struct obs_video_info ovi;
		if (!obs_get_video_info(&ovi))
			return false;
		canvas_cx = (float)ovi.base_width;
		canvas_cy = (float)ovi.base_height;
	}

	struct matrix4 box;
	obs_sceneitem_get_box_transform(item, &box);
	float min_x = 0.0f, max_x = 0.0f, min_y = 0.0f, max_y = 0.0f;
	for (int c = 0; c < 4; c++) {
		struct vec3 corner;
		vec3_set(&corner, (float)(c & 1), (float)(c >> 1), 0.0f);
		vec3_transform(&corner, &corner, &box);
		if (c == 0 || corner.x < min_x)
			min_x = corner.x;
		if (c == 0 || corner.x > max_x)
			max_x = corner.x;
		if (c == 0 || corner.y < min_y)
			min_y = corner.y;
		if (c == 0 || corner.y > max_y)
			max_y = corner.y;
	}

	/* Move just far enough to leave the canvas through the chosen edge
	 * (no move if the source is already past it). */
	const char *edge = strstr(obs_property_name(property), "_outside_");
	if (!edge)
		return false;
	edge += strlen("_outside_");
	struct vec2 shift = {.x = 0.0f, .y = 0.0f};
	if (strcmp(edge, "left") == 0) {
		shift.x = max_x > 0.0f ? -max_x : 0.0f;
	} else if (strcmp(edge, "right") == 0) {
		shift.x = canvas_cx - min_x > 0.0f ? canvas_cx - min_x : 0.0f;
	} else if (strcmp(edge, "top") == 0) {
		shift.y = max_y > 0.0f ? -max_y : 0.0f;
	} else if (strcmp(edge, "bottom") == 0) {
		shift.y = canvas_cy - min_y > 0.0f ? canvas_cy - min_y : 0.0f;
	} else {
		return false;
	}

	struct vec2 pos;
	obs_sceneitem_get_pos(item, &pos);
	vec2_add(&pos, &pos, &shift);
	scene_override_set_position(filter, idx, dir, &pos);
	return true;
}

static bool scene_override_source_changed(void *data, obs_properties_t *props, obs_property_t *property, obs_data_t *settings)
{
	struct scene_override_filter *filter = data;
	long long idx = 0;
	if (sscanf(obs_property_name(property), "entry_%lld_source", &idx) != 1)
		return false;
	scene_override_update_label(props, settings, scene_override_get_scene(filter), idx);
	return true;
}

static bool scene_override_list_add_item(obs_scene_t *scene, obs_sceneitem_t *item, void *data)
{
	UNUSED_PARAMETER(scene);
	obs_property_t *p = data;
	const char *name = obs_source_get_name(obs_sceneitem_get_source(item));
	obs_property_list_add_int(p, name ? name : "", obs_sceneitem_get_id(item));
	return true;
}

void prop_list_add_transitions(obs_property_t *p);

static void scene_override_add_direction(obs_properties_t *entry, long long idx, const char *dir, const char *label,
					 const char *zoom_label, const char *transition_label)
{
	char key[64];
	obs_properties_t *group = obs_properties_create();

	entry_dir_key(key, sizeof(key), idx, dir, "_x");
	obs_property_t *p = obs_properties_add_float(group, key, "X", -100000.0, 100000.0, 1.0);
	obs_property_float_set_suffix(p, " px");
	entry_dir_key(key, sizeof(key), idx, dir, "_y");
	p = obs_properties_add_float(group, key, "Y", -100000.0, 100000.0, 1.0);
	obs_property_float_set_suffix(p, " px");

	entry_dir_key(key, sizeof(key), idx, dir, "_get");
	obs_properties_add_button(group, key, obs_module_text("GetCurrentPosition"), scene_override_get_current_position);
	static const char *edges[][2] = {
		{"_outside_left", "OutsideCanvas.Left"},
		{"_outside_right", "OutsideCanvas.Right"},
		{"_outside_top", "OutsideCanvas.Top"},
		{"_outside_bottom", "OutsideCanvas.Bottom"},
	};
	for (size_t e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
		entry_dir_key(key, sizeof(key), idx, dir, edges[e][0]);
		obs_properties_add_button(group, key, obs_module_text(edges[e][1]), scene_override_outside_position);
	}

	entry_dir_key(key, sizeof(key), idx, dir, "");
	obs_properties_add_group(entry, key, obs_module_text(label), OBS_GROUP_CHECKABLE, group);

	group = obs_properties_create();
	entry_dir_key(key, sizeof(key), idx, dir, "_zoom");
	p = obs_properties_add_float_slider(group, key, obs_module_text("Zoom"), 0.0, 200.0, 1.0);
	obs_property_float_set_suffix(p, "%");
	entry_dir_key(key, sizeof(key), idx, dir, "_zoom_on");
	obs_properties_add_group(entry, key, obs_module_text(zoom_label), OBS_GROUP_CHECKABLE, group);

	group = obs_properties_create();
	entry_dir_key(key, sizeof(key), idx, dir, "_transition");
	p = obs_properties_add_list(group, key, obs_module_text("Transition"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	prop_list_add_transitions(p);
	entry_dir_key(key, sizeof(key), idx, dir, "_transition_on");
	obs_properties_add_group(entry, key, obs_module_text(transition_label), OBS_GROUP_CHECKABLE, group);
}

static void scene_override_filter_defaults(obs_data_t *settings)
{
	char key[64];
	for (long long i = 1; i <= MAX_ENTRIES; i++) {
		for (size_t d = 0; d < 2; d++) {
			entry_dir_key(key, sizeof(key), i, directions[d], "_zoom");
			obs_data_set_default_double(settings, key, 100.0);
			entry_dir_key(key, sizeof(key), i, directions[d], "_transition");
			obs_data_set_default_string(settings, key, "None");
		}
	}
}

static obs_properties_t *scene_override_filter_properties(void *data)
{
	struct scene_override_filter *filter = data;
	obs_properties_t *ppts = obs_properties_create();
	obs_properties_set_param(ppts, filter, NULL);

	obs_scene_t *scene = scene_override_get_scene(filter);
	if (!scene) {
		obs_properties_add_text(ppts, "scenes_only", obs_module_text("ScenesOnlyFilter"), OBS_TEXT_INFO);
		obs_properties_add_text(ppts, "plugin_info", PLUGIN_INFO, OBS_TEXT_INFO);
		return ppts;
	}

	obs_properties_add_text(ppts, "scene_override_info", obs_module_text("SceneOverrideInfo"), OBS_TEXT_INFO);

	char key[64];
	for (long long i = 1; i <= MAX_ENTRIES; i++) {
		obs_properties_t *entry = obs_properties_create();

		entry_key(key, sizeof(key), i, "_source");
		obs_property_t *p = obs_properties_add_list(entry, key, obs_module_text("Source"), OBS_COMBO_TYPE_LIST,
							    OBS_COMBO_FORMAT_INT);
		obs_property_list_add_int(p, "", 0);
		obs_scene_enum_items(scene, scene_override_list_add_item, p);
		obs_property_set_modified_callback2(p, scene_override_source_changed, filter);

		scene_override_add_direction(entry, i, "in", "AppearingPosition", "AppearingZoom", "AppearingTransition");
		scene_override_add_direction(entry, i, "out", "DisappearingPosition", "DisappearingZoom",
					     "DisappearingTransition");

		entry_key(key, sizeof(key), i, "_remove");
		obs_properties_add_button(entry, key, obs_module_text("RemoveSource"), scene_override_remove_clicked);

		entry_key(key, sizeof(key), i, "");
		obs_properties_add_group(ppts, key, key, OBS_GROUP_NORMAL, entry);
	}

	obs_properties_add_button(ppts, S_ENTRY_ADD, obs_module_text("AddSource"), scene_override_add_clicked);

	obs_data_t *settings = obs_source_get_settings(filter->source);
	scene_override_update_entries(ppts, settings, scene);
	obs_data_release(settings);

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
	long long id;
	const char *dir;
	struct scene_override_info *info;
};

/* Position and zoom are looked up independently: the first enabled entry for
 * the item that overrides each one wins. */
static void scene_override_lookup_filter(obs_source_t *parent, obs_source_t *child, void *param)
{
	UNUSED_PARAMETER(parent);
	struct scene_override_lookup *lookup = param;
	struct scene_override_info *info = lookup->info;
	if ((info->has_pos && info->has_zoom && info->has_transition) || !obs_source_enabled(child))
		return;
	if (strcmp(obs_source_get_unversioned_id(child), MOVE_TRANSITION_SCENE_OVERRIDE_FILTER_ID) != 0)
		return;
	obs_data_t *settings = obs_source_get_settings(child);
	if (!settings)
		return;
	long long count = entry_count(settings);
	char key[64];
	for (long long i = 1; i <= count; i++) {
		entry_key(key, sizeof(key), i, "_source");
		if (obs_data_get_int(settings, key) != lookup->id)
			continue;
		entry_dir_key(key, sizeof(key), i, lookup->dir, "");
		if (!info->has_pos && obs_data_get_bool(settings, key)) {
			info->has_pos = true;
			entry_dir_key(key, sizeof(key), i, lookup->dir, "_x");
			info->pos.x = (float)obs_data_get_double(settings, key);
			entry_dir_key(key, sizeof(key), i, lookup->dir, "_y");
			info->pos.y = (float)obs_data_get_double(settings, key);
		}
		entry_dir_key(key, sizeof(key), i, lookup->dir, "_zoom_on");
		if (!info->has_zoom && obs_data_get_bool(settings, key)) {
			info->has_zoom = true;
			entry_dir_key(key, sizeof(key), i, lookup->dir, "_zoom");
			info->zoom = (float)obs_data_get_double(settings, key) / 100.0f;
		}
		entry_dir_key(key, sizeof(key), i, lookup->dir, "_transition_on");
		if (!info->has_transition && obs_data_get_bool(settings, key)) {
			info->has_transition = true;
			entry_dir_key(key, sizeof(key), i, lookup->dir, "_transition");
			const char *transition = obs_data_get_string(settings, key);
			snprintf(info->transition, sizeof(info->transition), "%s",
				 transition && strlen(transition) ? transition : "None");
		}
	}
	obs_data_release(settings);
}

bool get_scene_override(obs_sceneitem_t *item, bool appearing, struct scene_override_info *info)
{
	if (!info)
		return false;
	memset(info, 0, sizeof(*info));
	if (!item)
		return false;
	obs_scene_t *scene = obs_sceneitem_get_scene(item);
	if (!scene)
		return false;
	struct scene_override_lookup lookup = {
		.id = (long long)obs_sceneitem_get_id(item),
		.dir = appearing ? "in" : "out",
		.info = info,
	};
	obs_source_enum_filters(obs_scene_get_source(scene), scene_override_lookup_filter, &lookup);
	return info->has_pos || info->has_zoom || info->has_transition;
}

struct obs_source_info move_transition_scene_override_filter = {
	.id = MOVE_TRANSITION_SCENE_OVERRIDE_FILTER_ID,
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = scene_override_filter_get_name,
	.create = scene_override_filter_create,
	.destroy = scene_override_filter_destroy,
	.get_properties = scene_override_filter_properties,
	.get_defaults = scene_override_filter_defaults,
	.video_render = scene_override_filter_video_render,
};
