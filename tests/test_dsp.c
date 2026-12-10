/*
 * Test mandiri untuk engine WSOLA (src/dsp.c) — TIDAK butuh OBS / libobs.
 * Build & jalankan:
 *   gcc -std=c17 -Wall -Wextra -O2 -I src src/dsp.c tests/test_dsp.c -lm -o /tmp/test_dsp
 *   /tmp/test_dsp
 * Keluar dengan kode 0 kalau semua test lolos.
 */
#include "dsp.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                                     \
	do {                                                                 \
		checks++;                                                    \
		if (!(cond)) {                                               \
			failures++;                                          \
			printf("FAIL: ");                                    \
			printf(__VA_ARGS__);                                 \
			printf("\n");                                        \
		}                                                            \
	} while (0)

static void fill_sine(float *buf, size_t n, uint32_t sr, double freq,
		      double amp)
{
	for (size_t i = 0; i < n; i++)
		buf[i] = (float)(amp * sin(2.0 * M_PI * freq * (double)i /
					    (double)sr));
}

static double rms(const float *buf, size_t n, size_t skip)
{
	double s = 0.0;
	for (size_t i = skip; i < n; i++)
		s += (double)buf[i] * (double)buf[i];
	return sqrt(s / (double)(n - skip));
}

static float peak(const float *buf, size_t n)
{
	float p = 0.0f;
	for (size_t i = 0; i < n; i++) {
		float a = fabsf(buf[i]);
		if (a > p)
			p = a;
	}
	return p;
}

static int has_nan_inf(const float *buf, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (!isfinite(buf[i]))
			return 1;
	}
	return 0;
}

/* Estimasi frekuensi dominan lewat zero-crossing, di bagian tengah
 * sinyal (lewati 200 ms awal supaya WSOLA sudah terisi). */
static double estimate_freq(const float *buf, size_t n, uint32_t sr)
{
	size_t start = n / 5;
	size_t crossings = 0;
	for (size_t i = start + 1; i < n; i++) {
		if ((buf[i - 1] < 0.0f && buf[i] >= 0.0f) ||
		    (buf[i - 1] >= 0.0f && buf[i] < 0.0f))
			crossings++;
	}
	double dur = (double)(n - start) / (double)sr;
	return (double)crossings / 2.0 / dur;
}

/* Magnitudo DFT pada satu frekuensi (Goertzel-like, direct sum) di
 * bagian tengah sinyal. Dipakai untuk rasio subharmonik. */
static double dft_mag(const float *buf, size_t n, uint32_t sr, double freq,
		      size_t start)
{
	double re = 0.0, im = 0.0;
	for (size_t i = start; i < n; i++) {
		double ph = 2.0 * M_PI * freq * (double)i / (double)sr;
		re += (double)buf[i] * cos(ph);
		im -= (double)buf[i] * sin(ph);
	}
	return sqrt(re * re + im * im) / (double)(n - start);
}

static double subharmonic_ratio(const float *buf, size_t n, uint32_t sr,
				double f0)
{
	size_t start = n / 5;
	double m0 = dft_mag(buf, n, sr, f0, start);
	double mhalf = dft_mag(buf, n, sr, f0 / 2.0, start);
	return m0 > 0.0 ? mhalf / m0 : 0.0;
}

static void process_all(vc_engine_t *e, float *buf, size_t n,
			uint32_t channels)
{
	/* Proses dalam blok 480 sampel (~10 ms di 48 kHz), seperti OBS. */
	float *planes[VC_MAX_CHANNELS];
	for (uint32_t c = 0; c < channels; c++)
		planes[c] = buf + (size_t)c * n;
	size_t done = 0;
	while (done < n) {
		uint32_t frames = (uint32_t)((n - done) < 480 ? (n - done) : 480);
		float *block_planes[VC_MAX_CHANNELS];
		for (uint32_t c = 0; c < channels; c++)
			block_planes[c] = planes[c] + done;
		vc_engine_process(e, block_planes, frames, channels);
		done += frames;
	}
}

int main(void)
{
	vc_engine_t e;
	memset(&e, 0, sizeof(e));

	/* --- Preset: hanya 4 (cute_droid, chipmunk, alien, custom) --- */
	vc_params_t p;
	CHECK(vc_preset_get("cute_droid", &p) &&
		      p.pitch_semitones == 8.0f &&
		      p.formant_semitones == 8.0f && p.mix == 1.0f &&
		      p.gain_db == 0.0f && p.window_ms == 40,
	      "preset cute_droid +8/+8");
	CHECK(vc_preset_get("droid", &p) && p.pitch_semitones == 8.0f,
	      "preset alias droid = cute_droid");
	CHECK(vc_preset_get("chipmunk", &p) && p.pitch_semitones == 8.0f &&
		      p.formant_semitones == 4.0f,
	      "preset chipmunk +8/+4");
	CHECK(vc_preset_get("alien", &p) && p.pitch_semitones == 5.0f &&
		      p.formant_semitones == -5.0f && p.mix == 1.0f &&
		      p.gain_db == 0.0f,
	      "preset alien +5/-5");
	CHECK(!vc_preset_get("custom", &p), "preset custom bukan preset");
	CHECK(!vc_preset_get("normal", &p), "preset normal sudah dihapus");
	CHECK(!vc_preset_get("berat", &p), "preset berat sudah dihapus");
	CHECK(!vc_preset_get("robot", &p), "preset robot sudah dihapus");
	CHECK(!vc_preset_get("deep", &p), "preset deep sudah dihapus");
	CHECK(!vc_preset_get("tidak-ada", &p), "preset tak dikenal ditolak");
	CHECK(!vc_preset_get(NULL, &p), "preset NULL ditolak");

	/* --- Init --- */
	CHECK(vc_engine_init(&e, 48000, 40), "init 48k/40ms");
	CHECK(e.ready && e.grain_samples == 1920, "grain 40ms = 1920 sampel");
	CHECK(!vc_engine_init(&e, 100, 40), "init sample rate tidak valid ditolak");
	CHECK(vc_engine_init(&e, 48000, 40), "init ulang setelah gagal");
	CHECK(vc_engine_init(&e, 48000, 60) && e.grain_samples == 2880,
	      "init 60ms = 2880 sampel");
	CHECK(vc_engine_init(&e, 48000, 40), "init kembali 40ms");

	const size_t N = 48000; /* 1 detik */
	float *buf = (float *)calloc(N * 2, sizeof(float));
	float *orig = (float *)calloc(N * 2, sizeof(float));
	if (!buf || !orig) {
		printf("FAIL: alokasi test\n");
		return 1;
	}

	/* --- 1. Passthrough bersih: pitch 0 + formant 0 = identitas --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	memcpy(orig, buf, N * sizeof(float));
	p.pitch_semitones = 0.0f;
	p.formant_semitones = 0.0f;
	p.mix = 1.0f;
	p.gain_db = 0.0f;
	p.window_ms = 40;
	vc_engine_set_params(&e, &p);
	process_all(&e, buf, N, 1);
	CHECK(memcmp(buf, orig, N * sizeof(float)) == 0,
	      "passthrough pitch 0/formant 0: output identik dengan input");
	CHECK(!has_nan_inf(buf, N), "passthrough: tanpa NaN/Inf");

	/* --- 2. Mix 0 = identitas persis --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	memcpy(orig, buf, N * sizeof(float));
	vc_preset_get("chipmunk", &p);
	p.mix = 0.0f;
	vc_engine_set_params(&e, &p);
	process_all(&e, buf, N, 1);
	CHECK(memcmp(buf, orig, N * sizeof(float)) == 0,
	      "mix 0: output identik dengan input");

	/* --- 3. Cute Droid: 440 Hz -> ~698 Hz, subharmonik kecil --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	vc_preset_get("cute_droid", &p);
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_droid = estimate_freq(buf, N, 48000);
	double sub_droid = subharmonic_ratio(buf, N, 48000, 698.46);
	CHECK(!has_nan_inf(buf, N), "cute_droid: tanpa NaN/Inf");
	CHECK(peak(buf, N) <= 1.0f, "cute_droid: peak <= 1.0 (%.3f)",
	      peak(buf, N));
	CHECK(rms(buf, N, N / 5) > 0.05, "cute_droid: RMS cukup (%.3f)",
	      rms(buf, N, N / 5));
	CHECK(f_droid > 640.0 && f_droid < 760.0,
	      "cute_droid: frekuensi ~698 Hz, terukur %.0f Hz", f_droid);
	CHECK(sub_droid < 0.05,
	      "cute_droid: rasio subharmonik %.3f (< 0.05, mesin lama 0.24 di +9)",
	      sub_droid);
	printf("info: cute_droid 440 Hz -> %.0f Hz (target ~698 Hz), subharmonik %.3f\n",
	       f_droid, sub_droid);

	/* --- 3b. Cute Droid dari 180 Hz (suara asli user) -> ~285 Hz --- */
	fill_sine(buf, N, 48000, 180.0, 0.5);
	vc_preset_get("cute_droid", &p);
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_180 = estimate_freq(buf, N, 48000);
	CHECK(f_180 > 260.0 && f_180 < 315.0,
	      "cute_droid 180 Hz -> ~285 Hz, terukur %.0f Hz", f_180);
	printf("info: cute_droid 180 Hz -> %.0f Hz (target ~285 Hz)\n", f_180);

	/* --- 3c. Alien: 440 Hz -> ~587 Hz, subharmonik kecil --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	vc_preset_get("alien", &p);
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_alien = estimate_freq(buf, N, 48000);
	double sub_alien = subharmonic_ratio(buf, N, 48000, 587.33);
	CHECK(!has_nan_inf(buf, N), "alien: tanpa NaN/Inf");
	CHECK(peak(buf, N) <= 1.0f, "alien: peak <= 1.0 (%.3f)",
	      peak(buf, N));
	CHECK(rms(buf, N, N / 5) > 0.05, "alien: RMS cukup (%.3f)",
	      rms(buf, N, N / 5));
	CHECK(f_alien > 540.0 && f_alien < 640.0,
	      "alien: frekuensi ~587 Hz, terukur %.0f Hz", f_alien);
	CHECK(sub_alien < 0.05,
	      "alien: rasio subharmonik %.3f (< 0.05)", sub_alien);
	printf("info: alien 440 Hz -> %.0f Hz (target ~587 Hz), subharmonik %.3f\n",
	       f_alien, sub_alien);

	/* --- 4. Chipmunk: 440 Hz -> ~698 Hz --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	vc_preset_get("chipmunk", &p);
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_chip = estimate_freq(buf, N, 48000);
	double sub_chip = subharmonic_ratio(buf, N, 48000, 698.46);
	CHECK(!has_nan_inf(buf, N), "chipmunk: tanpa NaN/Inf");
	CHECK(peak(buf, N) <= 1.0f, "chipmunk: peak <= 1.0 (%.3f)",
	      peak(buf, N));
	CHECK(f_chip > 640.0 && f_chip < 760.0,
	      "chipmunk: frekuensi ~698 Hz, terukur %.0f Hz", f_chip);
	CHECK(sub_chip < 0.05,
	      "chipmunk: rasio subharmonik %.3f (< 0.05, mesin lama 0.24 di +9)",
	      sub_chip);
	printf("info: chipmunk 440 Hz -> %.0f Hz (target ~698 Hz), subharmonik %.3f\n",
	       f_chip, sub_chip);

	/* --- 5. Pitch -12 manual: 440 Hz -> ~220 Hz --- */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	p.pitch_semitones = -12.0f;
	p.formant_semitones = 0.0f;
	p.mix = 1.0f;
	p.gain_db = 0.0f;
	p.window_ms = 40;
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_low = estimate_freq(buf, N, 48000);
	CHECK(f_low > 180.0 && f_low < 270.0,
	      "pitch -12: frekuensi ~220 Hz, terukur %.0f Hz", f_low);
	CHECK(!has_nan_inf(buf, N), "pitch -12: tanpa NaN/Inf");
	printf("info: pitch -12, 440 Hz -> %.0f Hz (target ~220 Hz)\n", f_low);

	/* --- 6. Formant saja (pitch 0): tidak mengacaukan frekuensi ---
	 * Bug mesin lama: pitch 0 + efek lain tetap lewat delay-line
	 * dan sine 440 Hz keluar acak 359-409 Hz. Di mesin baru,
	 * pitch 0 + formant hanya tilt ke dry, frekuensi tetap ~440. */
	fill_sine(buf, N, 48000, 440.0, 0.5);
	p.pitch_semitones = 0.0f;
	p.formant_semitones = 12.0f;
	p.mix = 1.0f;
	p.gain_db = 0.0f;
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	process_all(&e, buf, N, 1);
	double f_form = estimate_freq(buf, N, 48000);
	CHECK(!has_nan_inf(buf, N), "formant +12 (pitch 0): tanpa NaN/Inf");
	CHECK(peak(buf, N) <= 1.0f, "formant +12: peak <= 1.0 (%.3f)",
	      peak(buf, N));
	CHECK(f_form > 400.0 && f_form < 480.0,
	      "formant +12 pitch 0: frekuensi tetap ~440 Hz, terukur %.0f Hz",
	      f_form);
	printf("info: formant +12 pitch 0 -> %.0f Hz (harus ~440 Hz)\n", f_form);

	/* --- 7. Stereo 44.1 kHz, window 60 ms --- */
	vc_engine_free(&e);
	CHECK(vc_engine_init(&e, 44100, 60), "init 44.1k/60ms");
	CHECK(e.grain_samples == 2646, "grain 60ms @44.1k = 2646 sampel");
	fill_sine(buf, N, 44100, 440.0, 0.5);
	fill_sine(buf + N, N, 44100, 440.0, 0.5);
	vc_preset_get("cute_droid", &p);
	vc_engine_set_params(&e, &p);
	process_all(&e, buf, N, 2);
	CHECK(!has_nan_inf(buf, N * 2), "stereo 44.1k: tanpa NaN/Inf");
	CHECK(peak(buf, N * 2) <= 1.0f, "stereo: peak <= 1.0");

	/* --- 8. Stabilitas: 100 blok berurutan, gain +12 dB --- */
	vc_engine_free(&e);
	CHECK(vc_engine_init(&e, 48000, 40), "init ulang 48k/40ms");
	p.pitch_semitones = 5.0f;
	p.formant_semitones = 0.0f;
	p.gain_db = 12.0f;
	p.mix = 1.0f;
	vc_engine_set_params(&e, &p);
	vc_engine_reset(&e);
	for (int i = 0; i < 100; i++) {
		fill_sine(buf, 480, 48000, 440.0, 0.3);
		float *pl[1] = {buf};
		vc_engine_process(&e, pl, 480, 1);
		CHECK(!has_nan_inf(buf, 480), "stabilitas blok %d: tanpa NaN",
		      i);
		if (failures)
			break;
	}

	vc_engine_free(&e);
	free(buf);
	free(orig);

	printf("\n%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
