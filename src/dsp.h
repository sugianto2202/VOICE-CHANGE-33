/*
 * Voice Changer for OBS — engine WSOLA
 * Copyright (C) 2026 Andrianto
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * MESIN BARU (v2): WSOLA pitch shift, bukan delay-line.
 * Mesin lama (delay-line 2 grain + Hann, window 20 ms, tanpa FFT)
 * terdengar robotik untuk suara manusia: setiap 20 ms grain dipotong
 * di posisi tetap tanpa memperhatikan fase gelombang, jadi muncul
 * diskontinuitas berkala — subharmonik kuat di F0/2 (terukur 0.24
 * pada pitch +9, 0.06 pada +3) dan kesan metalik/grainy. Tweaking
 * preset (+9/+6, +3/+3, +1/-4) tidak menyelesaikan itu, karena
 * sumber robotiknya adalah mesinnya sendiri.
 *
 * WSOLA (Waveform Similarity Overlap-Add) bekerja sebaliknya:
 *   pitch x r = stretch durasi x r (pitch tetap) lalu resample
 *   r kali lebih cepat (pitch x r, durasi kembali normal).
 * Setiap grain dicari posisinya dengan korelasi silang terhadap
 * kelanjutan natural grain sebelumnya, jadi sambungan grain
 * mengikuti fase gelombang — tidak ada phase blurring seperti
 * phase vocoder, tidak ada potongan di posisi sembarangan seperti
 * delay-line. WSOLA "simple, cheap and good for speech", dan
 * dipakai justru saat latensi phase vocoder tidak bisa diterima.
 * Formant ikut bergeser bersama pitch (seperti tape): untuk suara
 * imut itu yang diinginkan — rongga suara terdengar lebih kecil.
 * Formant slider di bawah adalah tilt tambahan (jujur: bukan
 * formant spektral), lihat dsp.c.
 *
 * Kenapa bukan Signalsmith Stretch (phase vocoder STFT)?
 * Kualitasnya bagus untuk musik polifonik, tapi STFT menimbulkan
 * metallic ringing / phase blurring pada speech, blok defaultnya
 * 120 ms (latensi besar), dan butuh C++ + dependensi header.
 * Kenapa bukan PSOLA? Paling natural untuk speech monofonik, tapi
 * butuh pitch detection yang robust — rapuh kalau pitch tidak
 * stabil / ada noise / suara tidak bersuara (konsonan, desis).
 * WSOLA tidak butuh pitch detection sama sekali, murni C, tanpa
 * dependensi, tanpa FFT, latensi ~65 ms, CPU terukur (lihat
 * README_ID.md).
 *
 * Trade-off jujur: latensi naik dari ~20 ms menjadi ~65 ms
 * (default grain 40 ms), CPU naik dari ~0.3% menjadi ~1-2% satu
 * core. Sebagai gantinya subharmonik hampir hilang dan suara jauh
 * lebih natural. Ini tetap DSP, bukan AI voice conversion seperti
 * CapCut — tidak akan 1:1 identik, tapi jauh lebih dekat.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* OBS mendukung maksimal 8 channel audio (MAX_AUDIO_CHANNELS). */
#define VC_MAX_CHANNELS 8

/* Grain WSOLA, dalam milidetik. Default 40 ms (latensi total
 * ~65 ms). 60 ms lebih halus untuk pitch rendah, 80 ms paling
 * halus tapi latensi ~100 ms. */
#define VC_WINDOW_DEFAULT_MS 40
#define VC_WINDOW_MIN_MS 40
#define VC_WINDOW_MAX_MS 80

typedef struct vc_params {
	float pitch_semitones; /* -12 .. +12, 0 = tidak berubah */
	float formant_semitones; /* -12 .. +12, 0 = tanpa tilt.
	                            CATATAN: ini tilt spektral sederhana
	                            (boost/cut high), BUKAN formant
	                            shifting spektral sungguhan.
	                            Formant utama sudah ikut bergeser
	                            bersama pitch lewat resample
	                            (tape-like): pitch +3 menggeser
	                            formant +3 juga. */
	float mix; /* 0.0 = kering (dry) saja, 1.0 = efek (wet) saja */
	float gain_db; /* -12 .. +12 dB, diterapkan di akhir */
	uint32_t window_ms; /* 40 / 60 / 80 */
} vc_params_t;

/* Ukuran ring buffer internal (power of two). 32768 sampel @48 kHz
 * = 682 ms, jauh di atas latensi mesin (~100 ms), jadi tidak ada
 * risiko overwrite sebelum dibaca. */
#define VC_RING_LEN 32768
#define VC_RING_MASK (VC_RING_LEN - 1)

typedef struct vc_engine {
	vc_params_t params;
	uint32_t sample_rate;
	uint32_t grain_samples; /* N: sample_rate * window_ms / 1000 */
	uint32_t ana_hop; /* Ha = N / 4 */
	uint32_t syn_hop; /* Hs = round(Ha * stretch_factor) */
	uint32_t tol; /* radius pencarian korelasi, N / 8 */
	float pitch_factor; /* 2^(pitch/12) */
	float stretch_factor; /* = pitch_factor (S) */
	float gain_linear;
	float formant_alpha;
	float formant_boost; /* 0..0.8, untuk formant > 0 */

	/* Hann window, panjang grain_samples (maks 4096). */
	float hann[4096];

	/* Ring buffer input (dry), per channel. Ditulis dengan indeks
	 * absolut in_write; dibaca WSOLA di analysis_pos dan dry-mix
	 * di out_count. */
	float *in_ring[VC_MAX_CHANNELS];
	uint64_t in_write; /* indeks absolut sampel input berikutnya */
	uint64_t analysis_pos; /* indeks absolut grain ideal berikutnya */
	uint64_t prev_ana; /* indeks absolut grain sebelumnya (aktual) */
	bool have_prev; /* false sampai grain pertama selesai */

	/* Ring buffer hasil stretch (overlap-add), per channel, plus
	 * jumlah window (shared, karena window sama semua channel). */
	float *stretch_ring[VC_MAX_CHANNELS];
	float *win_ring;
	uint64_t synth_pos; /* indeks absolut grain berikutnya di stretch */
	uint64_t cleared_up_to; /* win/stretch sudah dibersihkan s.d. sini */

	/* Resampler: posisi baca (float) di waktu stretch. */
	double resample_pos;
	uint64_t out_count; /* jumlah sampel output yang sudah dihasilkan */
	uint64_t out_read; /* indeks absolut sampel output berikutnya */

	/* Ring buffer output (wet, setelah resample + tilt), per channel. */
	float *out_ring[VC_MAX_CHANNELS];

	/* State tilt formant per channel. */
	float formant_lp[VC_MAX_CHANNELS];

	bool ready;
} vc_engine_t;

/* Alokasi semua buffer sekali. Mengembalikan false kalau alokasi gagal
 * atau sample_rate tidak valid. Boleh dipanggil ulang untuk mengganti
 * sample rate / window (buffer lama dibebaskan dulu). */
bool vc_engine_init(vc_engine_t *engine, uint32_t sample_rate,
		    uint32_t window_ms);

/* Ubah parameter. Kalau window_ms berubah, buffer dialokasi ulang
 * SEKALI di sini — tidak pernah di dalam vc_engine_process(). */
void vc_engine_set_params(vc_engine_t *engine, const vc_params_t *params);

/* Reset state tanpa alokasi. Dipakai saat OBS memanggil update
 * setelah preset berubah, supaya tidak ada bunyi "lompat" dari sisa
 * buffer lama. */
void vc_engine_reset(vc_engine_t *engine);

/* Proses in-place: channels[i] adalah buffer float planar per channel,
 * masing-masing sepanjang `frames` sampel. Tidak ada alokasi di sini,
 * tidak ada thread baru. Kalau pitch 0 dan formant 0, passthrough
 * bersih (tidak lewat WSOLA sama sekali). Kalau pitch 0 tapi formant
 * != 0, hanya tilt yang diterapkan ke dry (tanpa WSOLA).
 * num_channels dijepit ke 1..VC_MAX_CHANNELS. */
void vc_engine_process(vc_engine_t *engine, float *const *channels,
		       uint32_t frames, uint32_t num_channels);

void vc_engine_free(vc_engine_t *engine);

/* Helper: isi vc_params_t dengan preset bawaan. Hanya ada 4 preset:
 * "cute_droid" (+8/+8), "chipmunk" (+8/+4), "alien" (+5/-5),
 * "custom" (custom bukan preset, return false). Alias "droid" =
 * cute_droid. */
bool vc_preset_get(const char *name, vc_params_t *out);

#ifdef __cplusplus
}
#endif
