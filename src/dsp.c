/*
 * Voice Changer for OBS — engine WSOLA
 * Copyright (C) 2026 Andrianto — GPLv2 (lihat LICENSE)
 *
 * CARA KERJA (v2, WSOLA):
 *   pitch x r = stretch durasi x r (pitch tetap) lalu resample
 *   r kali lebih cepat (pitch x r, durasi kembali normal).
 * Stretch memakai WSOLA: setiap grain dicari posisinya dengan
 * korelasi silang terhadap kelanjutan natural grain sebelumnya,
 * lalu di-overlap-add dengan window Hann. Sambungan grain mengikuti
 * fase gelombang, jadi tidak ada diskontinuitas berkala seperti
 * delay-line lama (yang memotong grain di posisi tetap setiap
 * 20 ms) dan tidak ada phase blurring seperti phase vocoder.
 *
 * Formant: pitch shift lewat resample menggeser formant bersama
 * pitch (tape-like) — untuk suara imut itu yang diinginkan.
 * Slider formant adalah tilt tambahan: formant > 0 boost high
 * (lebih terang), formant < 0 lowpass (lebih gelap). Ini BUKAN
 * formant shifting spektral sungguhan; didokumentasikan jujur
 * di dsp.h dan README.
 *
 * Passthrough bersih: kalau pitch 0 dan formant 0, WSOLA tidak
 * jalan sama sekali (output = dry). Kalau pitch 0 tapi formant
 * != 0, hanya tilt yang diterapkan ke dry (tanpa WSOLA). Ini
 * memperbaiki bug mesin lama: pitch_factor 1.0 tetap lewat
 * delay-line dan mengacaukan suara.
 */

#include "dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Panjang korelasi untuk pencarian grain (sampel). */
#define VC_CORR_LEN 256

static float vc_clamp_float(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static uint32_t vc_clamp_window_ms(uint32_t ms)
{
	if (ms < 50)
		return 40;
	if (ms < 70)
		return 60;
	return 80;
}

static void vc_free_rings(vc_engine_t *engine)
{
	for (uint32_t i = 0; i < VC_MAX_CHANNELS; i++) {
		free(engine->in_ring[i]);
		free(engine->stretch_ring[i]);
		free(engine->out_ring[i]);
		engine->in_ring[i] = NULL;
		engine->stretch_ring[i] = NULL;
		engine->out_ring[i] = NULL;
	}
	free(engine->win_ring);
	engine->win_ring = NULL;
}

static bool vc_alloc_rings(vc_engine_t *engine)
{
	for (uint32_t i = 0; i < VC_MAX_CHANNELS; i++) {
		engine->in_ring[i] =
			(float *)calloc(VC_RING_LEN, sizeof(float));
		engine->stretch_ring[i] =
			(float *)calloc(VC_RING_LEN, sizeof(float));
		engine->out_ring[i] =
			(float *)calloc(VC_RING_LEN, sizeof(float));
		if (!engine->in_ring[i] || !engine->stretch_ring[i] ||
		    !engine->out_ring[i]) {
			vc_free_rings(engine);
			return false;
		}
	}
	engine->win_ring = (float *)calloc(VC_RING_LEN, sizeof(float));
	if (!engine->win_ring) {
		vc_free_rings(engine);
		return false;
	}
	return true;
}

void vc_engine_reset(vc_engine_t *engine)
{
	if (!engine)
		return;
	for (uint32_t i = 0; i < VC_MAX_CHANNELS; i++) {
		if (engine->in_ring[i])
			memset(engine->in_ring[i], 0,
			       VC_RING_LEN * sizeof(float));
		if (engine->stretch_ring[i])
			memset(engine->stretch_ring[i], 0,
			       VC_RING_LEN * sizeof(float));
		if (engine->out_ring[i])
			memset(engine->out_ring[i], 0,
			       VC_RING_LEN * sizeof(float));
		engine->formant_lp[i] = 0.0f;
	}
	if (engine->win_ring)
		memset(engine->win_ring, 0, VC_RING_LEN * sizeof(float));
	engine->in_write = 0;
	engine->analysis_pos = 0;
	engine->prev_ana = 0;
	engine->have_prev = false;
	engine->synth_pos = 0;
	engine->cleared_up_to = 0;
	engine->resample_pos = 0.0;
	engine->out_count = 0;
	engine->out_read = 0;
}

bool vc_engine_init(vc_engine_t *engine, uint32_t sample_rate,
		    uint32_t window_ms)
{
	if (!engine || sample_rate < 8000 || sample_rate > 192000)
		return false;

	window_ms = vc_clamp_window_ms(window_ms);
	uint32_t grain = sample_rate * window_ms / 1000;
	if (grain < 512)
		return false;
	if (grain > 4096)
		grain = 4096;

	vc_free_rings(engine);
	if (!vc_alloc_rings(engine))
		return false;

	engine->sample_rate = sample_rate;
	engine->grain_samples = grain;
	engine->ana_hop = grain / 4;
	engine->tol = grain / 8;
	engine->params.window_ms = window_ms;
	engine->ready = false;

	/* Hann window: 0.5 * (1 - cos(2*pi*i/(N-1))). */
	for (uint32_t i = 0; i < grain; i++)
		engine->hann[i] = 0.5f * (1.0f - cosf(2.0f * (float)M_PI *
						       (float)i /
						       (float)(grain - 1)));

	vc_engine_reset(engine);
	/* set_params dipanggil sesudah init oleh pemanggil; syn_hop
	 * dihitung di sana dari pitch_factor. Sementara itu pakai
	 * pitch 1.0 supaya state konsisten. */
	engine->pitch_factor = 1.0f;
	engine->stretch_factor = 1.0f;
	engine->syn_hop = engine->ana_hop;
	engine->gain_linear = 1.0f;
	engine->formant_alpha = 0.0f;
	engine->formant_boost = 0.0f;
	engine->ready = true;
	return true;
}

void vc_engine_free(vc_engine_t *engine)
{
	if (!engine)
		return;
	vc_free_rings(engine);
	engine->ready = false;
	engine->sample_rate = 0;
	engine->grain_samples = 0;
}

void vc_engine_set_params(vc_engine_t *engine, const vc_params_t *params)
{
	if (!engine || !params)
		return;

	vc_params_t p = *params;
	p.pitch_semitones = vc_clamp_float(p.pitch_semitones, -12.0f, 12.0f);
	p.formant_semitones =
		vc_clamp_float(p.formant_semitones, -12.0f, 12.0f);
	p.mix = vc_clamp_float(p.mix, 0.0f, 1.0f);
	p.gain_db = vc_clamp_float(p.gain_db, -12.0f, 12.0f);
	p.window_ms = vc_clamp_window_ms(p.window_ms);

	/* Window berubah -> alokasi ulang SEKALI di sini, bukan per blok. */
	if (engine->ready && p.window_ms != engine->params.window_ms) {
		uint32_t sr = engine->sample_rate;
		vc_params_t keep = p;
		vc_engine_init(engine, sr, p.window_ms);
		engine->params = keep;
	} else {
		engine->params = p;
	}

	engine->pitch_factor =
		powf(2.0f, engine->params.pitch_semitones / 12.0f);
	engine->stretch_factor = engine->pitch_factor;
	engine->syn_hop = (uint32_t)(engine->ana_hop *
					      engine->stretch_factor +
				      0.5f);
	if (engine->syn_hop < 1)
		engine->syn_hop = 1;
	if (engine->syn_hop >= engine->grain_samples)
		engine->syn_hop = engine->grain_samples - 1;
	engine->gain_linear = powf(10.0f, engine->params.gain_db / 20.0f);

	if (engine->sample_rate == 0) {
		engine->formant_alpha = 0.0f;
		engine->formant_boost = 0.0f;
		return;
	}
	float sr = (float)engine->sample_rate;
	if (engine->params.formant_semitones < 0.0f) {
		float fc = 2500.0f *
			   powf(2.0f, engine->params.formant_semitones / 12.0f);
		engine->formant_alpha =
			1.0f - expf(-2.0f * (float)M_PI * fc / sr);
		engine->formant_boost = 0.0f;
	} else {
		engine->formant_alpha =
			1.0f - expf(-2.0f * (float)M_PI * 2500.0f / sr);
		engine->formant_boost =
			(engine->params.formant_semitones / 12.0f) * 0.8f;
	}
}

/* Korelasi ternormalisasi antara kandidat (input mulai `cand`) dan
 * target (input mulai `target`), panjang `len`, dijumlahkan di semua
 * channel. Skor dibagi norm kandidat supaya segmen keras tidak
 * selalu menang. */
static double vc_corr_score(vc_engine_t *e, uint64_t cand, uint64_t target,
			    uint32_t len, uint32_t num_channels)
{
	double dot = 0.0;
	double norm2 = 0.0;
	for (uint32_t c = 0; c < num_channels; c++) {
		const float *in = e->in_ring[c];
		for (uint32_t i = 0; i < len; i++) {
			double a = (double)in[(cand + i) & VC_RING_MASK];
			double b = (double)in[(target + i) & VC_RING_MASK];
			dot += a * b;
			norm2 += a * a;
		}
	}
	return dot / (sqrt(norm2) + 1e-6);
}

/* Satu langkah WSOLA: potong grain dari input (dengan pencarian
 * posisi terbaik) dan overlap-add ke stretch buffer. Dipanggil
 * berulang selama input cukup. */
static void vc_wsola_step(vc_engine_t *e, uint32_t num_channels)
{
	const uint32_t N = e->grain_samples;
	const uint32_t Ha = e->ana_hop;
	const uint32_t Hs = e->syn_hop;
	const uint32_t tol = e->tol;

	while (e->in_write - e->analysis_pos >= (uint64_t)N + tol) {
		uint64_t ideal = e->analysis_pos;
		int64_t delta = 0;

		if (e->have_prev && Hs < N) {
			/* Overlap dengan grain sebelumnya: panjang L. */
			uint32_t L = N - Hs;
			if (L > VC_CORR_LEN)
				L = VC_CORR_LEN;
			/* Target = kelanjutan natural grain sebelumnya:
			 * input mulai prev_ana + Hs. */
			uint64_t target = e->prev_ana + Hs;
			/* Batas pencarian: tidak boleh mundur sebelum 0. */
			int64_t d_min = -(int64_t)tol;
			if ((uint64_t)(-d_min) > ideal)
				d_min = -(int64_t)ideal;
			int64_t d_max = (int64_t)tol;
			/* Pencarian kasar (langkah 4) lalu halus (+-4). */
			double best = -1e30;
			int64_t best_d = 0;
			for (int64_t d = d_min; d <= d_max; d += 4) {
				double s = vc_corr_score(
					e, (uint64_t)((int64_t)ideal + d),
					target, L, num_channels);
				if (s > best) {
					best = s;
					best_d = d;
				}
			}
			for (int64_t d = best_d - 4; d <= best_d + 4; d++) {
				if (d < d_min || d > d_max)
					continue;
				double s = vc_corr_score(
					e, (uint64_t)((int64_t)ideal + d),
					target, L, num_channels);
				if (s > best) {
					best = s;
					best_d = d;
				}
			}
			delta = best_d;
		}

		uint64_t A = (uint64_t)((int64_t)ideal + delta);
		uint64_t S = e->synth_pos;
		for (uint32_t i = 0; i < N; i++) {
			float w = e->hann[i];
			uint64_t sidx = (S + i) & VC_RING_MASK;
			for (uint32_t c = 0; c < num_channels; c++)
				e->stretch_ring[c][sidx] +=
					e->in_ring[c][(A + i) & VC_RING_MASK] *
					w;
			e->win_ring[sidx] += w;
		}
		e->prev_ana = A;
		e->have_prev = true;
		e->analysis_pos += Ha;
		e->synth_pos += Hs;
	}
}

/* Resample hasil stretch menjadi output (wet), terapkan tilt formant
 * + mix + gain, tulis ke out_ring. */
static void vc_wsola_produce(vc_engine_t *e, uint32_t num_channels)
{
	const vc_params_t *p = &e->params;
	const float mix = p->mix;
	const float gain = e->gain_linear;
	const bool need_formant = (p->formant_semitones != 0.0f);
	const float alpha = e->formant_alpha;
	const float boost = e->formant_boost;
	const bool formant_neg = p->formant_semitones < 0.0f;

	/* Jangan baca 512 sampel stretch terakhir: OLA di sana belum
	 * lengkap (grain terbaru masih menumpuk). */
	if (e->synth_pos <= 512)
		return;
	while (e->resample_pos + 1.0 < (double)(e->synth_pos - 512)) {
		uint64_t idx0 = (uint64_t)e->resample_pos;
		double frac = e->resample_pos - (double)idx0;

		/* Bersihkan win/stretch yang sudah tidak dibutuhkan lagi
		 * (posisi < idx0), supaya saat ring berputar nilainya
		 * tidak menumpuk dari siklus sebelumnya. */
		while (e->cleared_up_to < idx0) {
			uint64_t cl = e->cleared_up_to & VC_RING_MASK;
			e->win_ring[cl] = 0.0f;
			for (uint32_t c = 0; c < num_channels; c++)
				e->stretch_ring[c][cl] = 0.0f;
			e->cleared_up_to++;
		}

		for (uint32_t c = 0; c < num_channels; c++) {
			float w0 = e->win_ring[idx0 & VC_RING_MASK];
			float w1 = e->win_ring[(idx0 + 1) & VC_RING_MASK];
			if (w0 < 0.2f)
				w0 = 0.2f;
			if (w0 > 10.0f)
				w0 = 10.0f;
			if (w1 < 0.2f)
				w1 = 0.2f;
			if (w1 > 10.0f)
				w1 = 10.0f;
			float s0 = e->stretch_ring[c][idx0 & VC_RING_MASK] / w0;
			float s1 = e->stretch_ring[c][(idx0 + 1) & VC_RING_MASK] /
				   w1;
			float wet = (float)((double)s0 * (1.0 - frac) +
					    (double)s1 * frac);

			if (need_formant) {
				float lp = e->formant_lp[c];
				if (formant_neg) {
					lp += alpha * (wet - lp);
					e->formant_lp[c] = lp;
					wet = lp;
				} else {
					lp += alpha * (wet - lp);
					e->formant_lp[c] = lp;
					wet = wet + boost * (wet - lp);
				}
			}

			/* Dry yang sejajar waktu: sampel input ke-out_count
			 * (output tertunda ~latensi dari input yang sama). */
			float dry = e->in_ring[c][e->out_count & VC_RING_MASK];
			float out = dry * (1.0f - mix) + wet * mix;
			e->out_ring[c][e->out_count & VC_RING_MASK] =
				vc_clamp_float(out * gain, -1.0f, 1.0f);
		}
		e->out_count++;
		e->resample_pos += (double)e->pitch_factor;
	}
}

void vc_engine_process(vc_engine_t *engine, float *const *channels,
		       uint32_t frames, uint32_t num_channels)
{
	if (!engine || !engine->ready || !channels || frames == 0)
		return;
	if (num_channels == 0)
		return;
	if (num_channels > VC_MAX_CHANNELS)
		num_channels = VC_MAX_CHANNELS;

	const vc_params_t *p = &engine->params;

	/* --- Mix 0 = dry saja, tanpa DSP dan tanpa latensi --- */
	if (p->mix <= 0.0f) {
		if (engine->gain_linear != 1.0f) {
			for (uint32_t c = 0; c < num_channels; c++) {
				if (!channels[c])
					continue;
				for (uint32_t n = 0; n < frames; n++)
					channels[c][n] = vc_clamp_float(
						channels[c][n] *
							engine->gain_linear,
						-1.0f, 1.0f);
			}
		}
		return;
	}

	/* --- Passthrough bersih: pitch 0 + formant 0 --- */
	if (p->pitch_semitones == 0.0f && p->formant_semitones == 0.0f) {
		if (engine->gain_linear != 1.0f) {
			for (uint32_t c = 0; c < num_channels; c++) {
				if (!channels[c])
					continue;
				for (uint32_t n = 0; n < frames; n++)
					channels[c][n] = vc_clamp_float(
						channels[c][n] *
							engine->gain_linear,
						-1.0f, 1.0f);
			}
		}
		return;
	}

	/* --- Tilt saja: pitch 0 tapi formant != 0 (tanpa WSOLA) --- */
	if (p->pitch_semitones == 0.0f) {
		const float alpha = engine->formant_alpha;
		const float boost = engine->formant_boost;
		const bool neg = p->formant_semitones < 0.0f;
		const float mix = p->mix;
		const float gain = engine->gain_linear;
		for (uint32_t c = 0; c < num_channels; c++) {
			float *buf = channels[c];
			if (!buf)
				continue;
			for (uint32_t n = 0; n < frames; n++) {
				float dry = buf[n];
				float wet = dry;
				float lp = engine->formant_lp[c];
				if (neg) {
					lp += alpha * (wet - lp);
					engine->formant_lp[c] = lp;
					wet = lp;
				} else {
					lp += alpha * (wet - lp);
					engine->formant_lp[c] = lp;
					wet = wet + boost * (wet - lp);
				}
				buf[n] = vc_clamp_float(
					(dry * (1.0f - mix) + wet * mix) * gain,
					-1.0f, 1.0f);
			}
		}
		return;
	}

	/* --- Jalur WSOLA --- */
	/* 1. Masukkan input ke ring buffer. */
	for (uint32_t n = 0; n < frames; n++) {
		for (uint32_t c = 0; c < num_channels; c++) {
			if (channels[c])
				engine->in_ring[c][engine->in_write &
						   VC_RING_MASK] =
					channels[c][n];
		}
		engine->in_write++;
	}

	/* 2. Stretch (WSOLA) + resample -> out_ring. */
	vc_wsola_step(engine, num_channels);
	vc_wsola_produce(engine, num_channels);

	/* 3. Keluarkan dari out_ring; kalau belum ada output (latensi
	 * awal ~65 ms), keluarkan dry supaya tidak ada jeda hening. */
	const float gain = engine->gain_linear;
	for (uint32_t n = 0; n < frames; n++) {
		if (engine->out_read < engine->out_count) {
			for (uint32_t c = 0; c < num_channels; c++) {
				if (channels[c])
					channels[c][n] =
						engine->out_ring[c]
							[engine->out_read &
							 VC_RING_MASK];
			}
			engine->out_read++;
		} else {
			for (uint32_t c = 0; c < num_channels; c++) {
				if (channels[c])
					channels[c][n] = vc_clamp_float(
						channels[c][n] * gain, -1.0f,
						1.0f);
			}
		}
	}
}

bool vc_preset_get(const char *name, vc_params_t *out)
{
	if (!name || !out)
		return false;

	/* Default: Cute Droid. */
	vc_params_t p = {
		.pitch_semitones = 8.0f,
		.formant_semitones = 8.0f,
		.mix = 1.0f,
		.gain_db = 0.0f,
		.window_ms = VC_WINDOW_DEFAULT_MS,
	};

	if (strcmp(name, "cute_droid") == 0 ||
	    strcmp(name, "droid") == 0) {
		/* Cute Droid — DIUBAH 2026-12-10 dari +3/+3 menjadi
		 * +8/+8 atas permintaan Andrianto setelah mencoba mesin
		 * WSOLA. Alasan: +3 memang cocok dengan pengukuran
		 * CapCut (~180 Hz -> ~210 Hz), tapi dengan WSOLA yang
		 * halus, pitch +8 sudah tidak lagi robotik seperti di
		 * delay-line lama (di sana +9 terdengar cempreng kasar
		 * dan subharmonik 0.24). Di WSOLA, +8 memberi kesan
		 * cempreng imut yang dicari user — 180 Hz -> ~285 Hz,
		 * 440 Hz -> ~698 Hz — dengan subharmonik tetap ~0.001.
		 * Formant +8: tilt tambahan paling terang, sejalan
		 * dengan pitch. Tanpa AM, tanpa echo. */
	} else if (strcmp(name, "chipmunk") == 0) {
		p.pitch_semitones = 8.0f;
		p.formant_semitones = 4.0f;
	} else if (strcmp(name, "alien") == 0) {
		/* Alien: pitch naik (+5) tapi formant turun (-5).
		 * Suara tinggi tapi rongga suara terdengar besar/gelap
		 * — kombinasi yang tidak wajar, jadi terasa "alien".
		 * Berbeda jelas dari Cute Droid (+8/+8, terang) dan
		 * Chipmunk (+8/+4, cempreng): pitch Alien lebih rendah,
		 * dan tilt-nya negatif. Tanpa AM, tanpa echo. */
		p.pitch_semitones = 5.0f;
		p.formant_semitones = -5.0f;
	} else {
		/* "custom", "normal", "berat", "robot", "deep"
		 * dan nama lain: bukan preset lagi (dihapus di v2). */
		return false;
	}

	*out = p;
	return true;
}
