/*
 * Voice Changer for OBS
 * Copyright (C) 2026 Andrianto
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Filter audio OBS (OBS_SOURCE_TYPE_FILTER + OBS_SOURCE_AUDIO).
 * Satu thread saja — semua pemrosesan terjadi di dalam callback
 * filter_audio yang dipanggil OBS. Tidak ada thread tambahan, tidak
 * ada virtual audio driver, tidak ada GUI tambahan, tidak ada proses
 * background. DSP-nya ada di dsp.c (WSOLA, tanpa AI, tanpa FFT).
 */

#include <obs-module.h>
#include <plugin-support.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dsp.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define VC_ID "obs-voice-changer"

struct voice_changer {
	obs_source_t *source;
	vc_engine_t engine;
	vc_params_t params;
	char last_preset[32];
};

static void voice_changer_update(void *data, obs_data_t *settings);

static const char *voice_changer_get_name(void *type_data)
{
	(void)type_data;
	return obs_module_text("Voice Changer");
}

/* Jumlah channel dari speaker layout parent source (mic biasanya
 * mono/stereo). Pemetaan ini sama dengan get_audio_channels() di
 * libobs/media-io/audio-io.h, ditulis manual supaya tidak bergantung
 * pada header internal tersebut. */
static uint32_t vc_channel_count(obs_source_t *source)
{
	if (!source)
		return 2;
	switch (obs_source_get_speaker_layout(source)) {
	case SPEAKERS_MONO:
		return 1;
	case SPEAKERS_STEREO:
		return 2;
	case SPEAKERS_2POINT1:
		return 3;
	case SPEAKERS_4POINT0:
		return 4;
	case SPEAKERS_4POINT1:
		return 5;
	case SPEAKERS_5POINT1:
		return 6;
	case SPEAKERS_7POINT1:
		return 8;
	default:
		return 2;
	}
}

static uint32_t vc_current_sample_rate(void)
{
	struct obs_audio_info ai;
	if (obs_get_audio_info(&ai) && ai.samples_per_sec >= 8000)
		return ai.samples_per_sec;
	return 48000;
}

static void *voice_changer_create(obs_data_t *settings, obs_source_t *source)
{
	struct voice_changer *ctx =
		(struct voice_changer *)calloc(1, sizeof(*ctx));
	if (!ctx)
		return NULL;

	ctx->source = source;

	/* Preset default = Cute Droid (lihat dsp.c). */
	vc_preset_get("cute_droid", &ctx->params);
	snprintf(ctx->last_preset, sizeof(ctx->last_preset), "cute_droid");

	uint32_t sr = vc_current_sample_rate();
	if (!vc_engine_init(&ctx->engine, sr, VC_WINDOW_DEFAULT_MS)) {
		free(ctx);
		return NULL;
	}
	vc_engine_set_params(&ctx->engine, &ctx->params);

	/* Terapkan settings yang tersimpan (kalau ada), lewat update. */
	if (settings)
		voice_changer_update(ctx, settings);

	return ctx;
}

static void voice_changer_destroy(void *data)
{
	struct voice_changer *ctx = (struct voice_changer *)data;
	if (!ctx)
		return;
	vc_engine_free(&ctx->engine);
	free(ctx);
}

static void voice_changer_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "preset", "cute_droid");
	obs_data_set_default_double(settings, "pitch", 8.0);
	obs_data_set_default_double(settings, "formant", 8.0);
	obs_data_set_default_double(settings, "mix", 100.0);
	obs_data_set_default_double(settings, "gain", 0.0);
	obs_data_set_default_int(settings, "window_ms", VC_WINDOW_DEFAULT_MS);
}

/* Callback saat user memilih preset di panel Properties.
 * Menulis nilai preset ke settings (pitch/formant/mix/gain) supaya
 * slider di panel ikut berubah dan nilai yang tersimpan konsisten
 * dengan preset yang dipilih. Window tidak disentuh: pilihan
 * 40/60/80 ms user dipertahankan.
 *
 * Tidak ada loop tak berujung: callback ini hanya dipanggil OBS
 * saat user mengubah properti "preset" di UI, bukan saat
 * obs_data_set_* dipanggil di sini — dan callback ini tidak pernah
 * menulis properti "preset" itu sendiri, hanya properti lain yang
 * tidak punya modified callback. Return true = OBS me-refresh
 * panel supaya slider menampilkan nilai baru. */
static bool vc_preset_modified(obs_properties_t *props,
			       obs_property_t *property, obs_data_t *settings)
{
	(void)props;
	(void)property;
	if (!settings)
		return false;

	const char *preset = obs_data_get_string(settings, "preset");
	if (!preset || strcmp(preset, "custom") == 0)
		return false;

	vc_params_t p;
	if (!vc_preset_get(preset, &p))
		return false;

	/* Mix di settings disimpan sebagai persen 0..100, di vc_params_t
	 * sebagai 0.0..1.0. */
	obs_data_set_double(settings, "pitch", (double)p.pitch_semitones);
	obs_data_set_double(settings, "formant",
			    (double)p.formant_semitones);
	obs_data_set_double(settings, "mix", (double)p.mix * 100.0);
	obs_data_set_double(settings, "gain", (double)p.gain_db);
	return true;
}

static obs_properties_t *voice_changer_get_properties(void *data)
{
	(void)data;
	obs_properties_t *props = obs_properties_create();

	obs_property_t *preset = obs_properties_add_list(
		props, "preset", "Preset", OBS_COMBO_TYPE_LIST,
		OBS_COMBO_FORMAT_STRING);
	obs_property_set_modified_callback(preset, vc_preset_modified);
	obs_property_list_add_string(preset, "Cute Droid (ala CapCut)",
				     "cute_droid");
	obs_property_list_add_string(preset, "Chipmunk / Anak Kecil",
				     "chipmunk");
	obs_property_list_add_string(preset, "Alien", "alien");
	obs_property_list_add_string(preset, "Custom (manual)", "custom");

	obs_properties_add_float_slider(props, "pitch", "Pitch (semitone)",
					-12.0, 12.0, 0.5);
	obs_properties_add_float_slider(props, "formant",
					"Formant (warna suara)", -12.0, 12.0,
					0.5);
	obs_properties_add_float_slider(props, "mix", "Mix efek (%)", 0.0,
					100.0, 1.0);
	obs_properties_add_float_slider(props, "gain", "Gain (dB)", -12.0,
					12.0, 0.5);

	obs_property_t *window = obs_properties_add_list(
		props, "window_ms", "Ukuran grain (latensi / kualitas)",
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(window, "40 ms — Halus (default)", 40);
	obs_property_list_add_int(window, "60 ms — Lebih halus", 60);
	obs_property_list_add_int(window, "80 ms — Paling halus", 80);

	obs_properties_add_text(
		props, "info",
		"Mesin WSOLA: pitch digeser dengan time-stretch + resample, "
		"grain dicari posisinya lewat korelasi — jauh lebih halus "
		"dari delay-line lama, tanpa modulasi robot. Latensi "
		"sekitar 65 ms (40 ms) sampai 100 ms (80 ms). "
		"Memilih preset langsung mengisi slider sesuai preset; "
		"slider hanya berlaku kalau Preset = Custom (manual).",
		OBS_TEXT_INFO);

	return props;
}

static void voice_changer_update(void *data, obs_data_t *settings)
{
	struct voice_changer *ctx = (struct voice_changer *)data;
	if (!ctx || !settings)
		return;

	/* Kalau sample rate OBS berubah, alokasi ulang buffer sekali. */
	uint32_t sr = vc_current_sample_rate();
	if (!ctx->engine.ready || sr != ctx->engine.sample_rate) {
		if (!vc_engine_init(&ctx->engine, sr,
				    (uint32_t)obs_data_get_int(settings,
							       "window_ms"))) {
			return;
		}
	}

	const char *preset = obs_data_get_string(settings, "preset");
	if (!preset)
		preset = "cute_droid";

	bool preset_changed =
		strncmp(preset, ctx->last_preset, sizeof(ctx->last_preset)) != 0;
	snprintf(ctx->last_preset, sizeof(ctx->last_preset), "%s", preset);

	vc_params_t p;
	if (strcmp(preset, "custom") != 0 && vc_preset_get(preset, &p)) {
		/* Preset SELALU menang: setiap update() memakai nilai
		 * vc_preset_get(preset). last_preset hanya dipakai untuk
		 * memutuskan kapan buffer di-reset. Slider manual hanya
		 * berlaku kalau preset = "custom". */
		/* Window dari preset: pertahankan pilihan user (40/60/80). */
		p.window_ms = (uint32_t)obs_data_get_int(settings, "window_ms");
		if (p.window_ms != 40 && p.window_ms != 60 &&
		    p.window_ms != 80)
			p.window_ms = VC_WINDOW_DEFAULT_MS;
		ctx->params = p;
		vc_engine_set_params(&ctx->engine, &ctx->params);
		/* Bersihkan sisa buffer supaya transisi preset tidak bunyi
		 * "lompat". */
		if (preset_changed)
			vc_engine_reset(&ctx->engine);
		return;
	}

	/* "custom" (atau nama tak dikenal): nilai manual (slider). */
	p.pitch_semitones = (float)obs_data_get_double(settings, "pitch");
	p.formant_semitones =
		(float)obs_data_get_double(settings, "formant");
	p.mix = (float)obs_data_get_double(settings, "mix") / 100.0f;
	p.gain_db = (float)obs_data_get_double(settings, "gain");
	p.window_ms = (uint32_t)obs_data_get_int(settings, "window_ms");
	if (p.window_ms != 40 && p.window_ms != 60 && p.window_ms != 80)
		p.window_ms = VC_WINDOW_DEFAULT_MS;

	ctx->params = p;
	vc_engine_set_params(&ctx->engine, &ctx->params);
}

static struct obs_audio_data *voice_changer_filter_audio(
	void *data, struct obs_audio_data *audio)
{
	struct voice_changer *ctx = (struct voice_changer *)data;
	if (!ctx || !audio || audio->frames == 0)
		return audio;

	/* OBS memberi audio float planar. Kalau sample rate berubah
	 * di tengah jalan, alokasi ulang sekali (jarang terjadi). */
	uint32_t sr = vc_current_sample_rate();
	if (!ctx->engine.ready || sr != ctx->engine.sample_rate) {
		if (!vc_engine_init(&ctx->engine, sr,
				    ctx->engine.params.window_ms))
			return audio;
		vc_engine_set_params(&ctx->engine, &ctx->params);
	}

	uint32_t channels = vc_channel_count(ctx->source);
	if (channels > VC_MAX_CHANNELS)
		channels = VC_MAX_CHANNELS;

	float *planes[VC_MAX_CHANNELS];
	for (uint32_t i = 0; i < channels; i++)
		planes[i] = (float *)audio->data[i];

	/* Proses in-place, tanpa alokasi, di thread audio OBS. */
	vc_engine_process(&ctx->engine, planes, audio->frames, channels);
	return audio;
}

bool obs_module_load(void)
{
	struct obs_source_info info = {0};
	info.id = VC_ID;
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_AUDIO;
	info.get_name = voice_changer_get_name;
	info.create = voice_changer_create;
	info.destroy = voice_changer_destroy;
	info.get_defaults = voice_changer_get_defaults;
	info.get_properties = voice_changer_get_properties;
	info.update = voice_changer_update;
	info.filter_audio = voice_changer_filter_audio;

	obs_register_source(&info);
	obs_log(LOG_INFO, "Voice Changer loaded (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_log(LOG_INFO, "Voice Changer unloaded");
}
