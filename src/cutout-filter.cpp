/*
obs-longpipe-background
Copyright (C) 2026 RSM Smart Music & Dance Academy

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "matting.h"

#include <obs-module.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <plugin-support.h>

#include <algorithm>
#include <vector>

#define S_QUALITY "quality"
#define S_USE_GPU "use_gpu"
#define S_SMOOTHNESS "smoothness"
#define S_SHARPNESS "sharpness"
#define S_BRIGHTEN "brighten"
#define S_IN_STEP "in_step"

#define T_(s) obs_module_text(s)

namespace {

constexpr int kPictures = 6;

struct Picture {
	gs_texrender_t *tr = nullptr;
	uint64_t id = 0;
	uint32_t w = 0, h = 0;
};

struct Filter {
	obs_source_t *context = nullptr;
	Matting matting;

	gs_effect_t *effect = nullptr;
	gs_eparam_t *p_mask = nullptr, *p_texel = nullptr, *p_sharpness = nullptr, *p_brighten = nullptr;

	gs_texrender_t *half = nullptr;  // camera picture at up to 2x model size
	gs_texrender_t *small = nullptr; // camera picture at model size
	gs_stagesurf_t *stage = nullptr;

	Picture pics[kPictures];
	int next_pic = 0;
	uint64_t frame_counter = 0;
	gs_texture_t *shown = nullptr;
	bool in_step = true;

	gs_texture_t *mask_tex = nullptr;
	uint32_t mask_w = 0, mask_h = 0;
	std::vector<uint8_t> mask;
	uint64_t mask_version = 0;
	uint64_t mask_frame = 0;

	bool frame_due = false; // OBS may draw a source several times a frame (preview, projectors)

	float sharpness = 1.0f;
	float brighten = 0.0f;
};

const char *filter_name(void *)
{
	return T_("FilterName");
}

void filter_update(void *data, obs_data_t *settings)
{
	auto *f = static_cast<Filter *>(data);
	auto q = (Matting::Quality)std::clamp((int)obs_data_get_int(settings, S_QUALITY), 0, 3);
	f->matting.configure(q, obs_data_get_bool(settings, S_USE_GPU));
	f->matting.set_smoothing((float)obs_data_get_int(settings, S_SMOOTHNESS) / 100.0f);
	f->sharpness = (float)obs_data_get_double(settings, S_SHARPNESS);
	f->brighten = (float)obs_data_get_int(settings, S_BRIGHTEN) / 100.0f;
	f->in_step = obs_data_get_bool(settings, S_IN_STEP);
}

void filter_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, S_QUALITY, (int)Matting::Quality::Auto);
	obs_data_set_default_bool(settings, S_USE_GPU, true);
	obs_data_set_default_int(settings, S_SMOOTHNESS, 25);
	obs_data_set_default_bool(settings, S_IN_STEP, true);
	obs_data_set_default_double(settings, S_SHARPNESS, 1.0);
	obs_data_set_default_int(settings, S_BRIGHTEN, 0);
}

obs_properties_t *filter_properties(void *data)
{
	auto *f = static_cast<Filter *>(data);
	obs_properties_t *props = obs_properties_create();

	obs_property_t *q =
		obs_properties_add_list(props, S_QUALITY, T_("Quality"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(q, T_("Quality.Auto"), (int)Matting::Quality::Auto);
	obs_property_list_add_int(q, T_("Quality.Best"), (int)Matting::Quality::Best);
	obs_property_list_add_int(q, T_("Quality.Balanced"), (int)Matting::Quality::Balanced);
	obs_property_list_add_int(q, T_("Quality.Fast"), (int)Matting::Quality::Fast);
#ifdef _WIN32
	obs_properties_add_bool(props, S_USE_GPU, T_("UseGpu"));
#endif
	obs_properties_add_bool(props, S_IN_STEP, T_("InStep"));
	obs_properties_add_int_slider(props, S_SMOOTHNESS, T_("Smoothness"), 0, 100, 5);
	obs_properties_add_float_slider(props, S_SHARPNESS, T_("Sharpness"), 0.5, 4.0, 0.1);
	obs_properties_add_int_slider(props, S_BRIGHTEN, T_("Brighten"), 0, 100, 5);

	if (f) {
		std::string status = f->matting.status();
		if (status.empty())
			status = T_("Status.Starting");
		obs_property_t *info = obs_properties_add_text(props, "status", T_("Status"), OBS_TEXT_INFO);
		obs_property_set_long_description(info, status.c_str());
		obs_property_text_set_info_type(info, OBS_TEXT_INFO_NORMAL);
		// The text shown for an info field is its description.
		obs_property_set_description(info, (std::string(T_("Status")) + ": " + status).c_str());
	}
	return props;
}

void *filter_create(obs_data_t *settings, obs_source_t *context)
{
	auto *f = new Filter();
	f->context = context;

	char *path = obs_module_file("effects/longpipe_mask.effect");
	obs_enter_graphics();
	f->half = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	f->small = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	for (auto &p : f->pics)
		p.tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (path) {
		char *errors = nullptr;
		f->effect = gs_effect_create_from_file(path, &errors);
		if (!f->effect)
			obs_log(LOG_ERROR, "could not load mask effect: %s", errors ? errors : "unknown error");
		bfree(errors);
	}
	if (f->effect) {
		f->p_mask = gs_effect_get_param_by_name(f->effect, "mask");
		f->p_texel = gs_effect_get_param_by_name(f->effect, "mask_texel");
		f->p_sharpness = gs_effect_get_param_by_name(f->effect, "sharpness");
		f->p_brighten = gs_effect_get_param_by_name(f->effect, "brighten");
	}
	obs_leave_graphics();
	bfree(path);

	filter_update(f, settings);
	return f;
}

void filter_destroy(void *data)
{
	auto *f = static_cast<Filter *>(data);
	obs_enter_graphics();
	gs_texrender_destroy(f->half);
	gs_texrender_destroy(f->small);
	gs_stagesurface_destroy(f->stage);
	for (auto &p : f->pics)
		gs_texrender_destroy(p.tr);
	gs_texture_destroy(f->mask_tex);
	gs_effect_destroy(f->effect);
	obs_leave_graphics();
	delete f;
}

// Draws the filter's input (the camera picture) into a texture render target.
void render_target(Filter *f, gs_texrender_t *tr, obs_source_t *target, uint32_t w, uint32_t h)
{
	gs_texrender_reset(tr);
	if (!gs_texrender_begin(tr, w, h))
		return;
	struct vec4 clear;
	vec4_zero(&clear);
	gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
	gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	// Same rule as obs_source_process_filter_begin(): a plain source is drawn
	// directly, otherwise the next filter in the chain draws it.
	obs_source_t *parent = obs_filter_get_parent(f->context);
	uint32_t flags = parent ? obs_source_get_output_flags(parent) : 0;
	if (target == parent && (flags & (OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_ASYNC)) == 0)
		obs_source_default_render(target);
	else
		obs_source_video_render(target);
	gs_blend_state_pop();
	gs_texrender_end(tr);
}

void draw_texture(gs_texture_t *tex, uint32_t sw, uint32_t sh)
{
	gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_effect_set_texture(gs_effect_get_param_by_name(def, "image"), tex);
	while (gs_effect_loop(def, "Draw"))
		gs_draw_sprite(tex, 0, sw, sh);
}

// Scales this frame's picture down to the model's size, reads it back and hands it
// to the model straight away (the picture is tiny, so the read-back is quick).
void feed_model(Filter *f, gs_texture_t *pic, uint32_t w, uint32_t h, uint64_t id)
{
	uint32_t mw, mh;
	f->matting.input_size(mw, mh);
	if (!mw || !mh)
		return;

	// Two-step downscale keeps fine detail (hair) from aliasing.
	uint32_t hw = std::min(w, mw * 2), hh = std::min(h, mh * 2);
	struct vec4 clear;
	vec4_zero(&clear);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);

	gs_texrender_reset(f->half);
	if (gs_texrender_begin(f->half, hw, hh)) {
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
		draw_texture(pic, w, h);
		gs_texrender_end(f->half);
	}
	gs_texture_t *half_tex = gs_texrender_get_texture(f->half);
	gs_texrender_reset(f->small);
	bool ok = half_tex && gs_texrender_begin(f->small, mw, mh);
	if (ok) {
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)hw, 0.0f, (float)hh, -100.0f, 100.0f);
		draw_texture(half_tex, hw, hh);
		gs_texrender_end(f->small);
	}
	gs_blend_state_pop();
	if (!ok)
		return;

	if (f->stage && (gs_stagesurface_get_width(f->stage) != mw || gs_stagesurface_get_height(f->stage) != mh)) {
		gs_stagesurface_destroy(f->stage);
		f->stage = nullptr;
	}
	if (!f->stage)
		f->stage = gs_stagesurface_create(mw, mh, GS_BGRA);
	if (!f->stage)
		return;
	gs_stage_texture(f->stage, gs_texrender_get_texture(f->small));
	uint8_t *bits = nullptr;
	uint32_t linesize = 0;
	if (gs_stagesurface_map(f->stage, &bits, &linesize)) {
		f->matting.submit(bits, linesize, mw, mh, id);
		gs_stagesurface_unmap(f->stage);
	}
}

void upload_mask(Filter *f)
{
	uint32_t w = 0, h = 0;
	if (!f->matting.fetch_mask(f->mask, w, h, f->mask_version, f->mask_frame))
		return;
	if (!f->mask_tex || w != f->mask_w || h != f->mask_h) {
		gs_texture_destroy(f->mask_tex);
		f->mask_tex = gs_texture_create(w, h, GS_R8, 1, nullptr, GS_DYNAMIC);
		f->mask_w = w;
		f->mask_h = h;
	}
	if (f->mask_tex)
		gs_texture_set_image(f->mask_tex, f->mask.data(), w, false);
}

void filter_tick(void *data, float)
{
	static_cast<Filter *>(data)->frame_due = true;
}

void filter_render(void *data, gs_effect_t *)
{
	auto *f = static_cast<Filter *>(data);
	obs_source_t *target = obs_filter_get_target(f->context);
	uint32_t w = target ? obs_source_get_base_width(target) : 0;
	uint32_t h = target ? obs_source_get_base_height(target) : 0;
	if (!w || !h || !f->effect) {
		obs_source_skip_video_filter(f->context);
		return;
	}

	if (f->frame_due) {
		f->frame_due = false;
		// Keep the last few camera pictures, so each mask can be laid over the very
		// picture it was made from (the cutout then never trails behind you).
		Picture &slot = f->pics[f->next_pic];
		f->next_pic = (f->next_pic + 1) % kPictures;
		render_target(f, slot.tr, target, w, h);
		slot.id = ++f->frame_counter;
		slot.w = w;
		slot.h = h;
		if (gs_texture_t *tex = gs_texrender_get_texture(slot.tr))
			feed_model(f, tex, w, h, slot.id);
		upload_mask(f);

		// Choose the picture to show.
		const Picture *show = &slot;
		if (f->in_step && f->mask_tex) {
			const Picture *oldest = nullptr;
			for (const Picture &p : f->pics) {
				if (!p.id || p.w != w || p.h != h)
					continue;
				if (p.id == f->mask_frame) {
					show = &p;
					oldest = nullptr;
					break;
				}
				if (p.id > f->mask_frame && (!oldest || p.id < oldest->id))
					oldest = &p;
			}
			if (oldest)
				show = oldest;
		}
		f->shown = gs_texrender_get_texture(show->tr);
	}

	// Until the first mask arrives, show the camera unchanged.
	if (!f->mask_tex || !f->shown) {
		obs_source_skip_video_filter(f->context);
		return;
	}

	struct vec2 texel;
	vec2_set(&texel, 1.0f / (float)f->mask_w, 1.0f / (float)f->mask_h);
	gs_effect_set_texture(gs_effect_get_param_by_name(f->effect, "image"), f->shown);
	gs_effect_set_texture(f->p_mask, f->mask_tex);
	gs_effect_set_vec2(f->p_texel, &texel);
	gs_effect_set_float(f->p_sharpness, f->sharpness);
	gs_effect_set_float(f->p_brighten, f->brighten);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
	while (gs_effect_loop(f->effect, "Draw"))
		gs_draw_sprite(f->shown, 0, w, h);
	gs_blend_state_pop();
}

} // namespace

extern "C" void register_longpipe_filter(void)
{
	struct obs_source_info info = {};
	info.id = "longpipe_background_filter";
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO;
	info.get_name = filter_name;
	info.create = filter_create;
	info.destroy = filter_destroy;
	info.update = filter_update;
	info.get_defaults = filter_defaults;
	info.get_properties = filter_properties;
	info.video_tick = filter_tick;
	info.video_render = filter_render;
	obs_register_source(&info);
}
