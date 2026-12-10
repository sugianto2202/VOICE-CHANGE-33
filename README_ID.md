# Voice Changer untuk OBS Studio

Plugin filter audio native untuk **OBS Studio 33 (Windows x64)**.
Pasang di mikrofon sebagai Filter, suara berubah **real-time** saat
streaming / recording — tanpa aplikasi tambahan, tanpa virtual audio
driver, tanpa proses background.

> ⚠️ **Belum ada file `.dll` di repo ini.** DLL Windows hanya didapat
> lewat build — cara termudah: push repo ini ke GitHub, lalu download
> hasil build dari tab **Actions** (lihat "Cara mendapatkan DLL").
> Jangan mencari file DLL di sini, karena memang belum dibuat.

## OBS 33 — baca dulu

Plugin ini di-build untuk **OBS Studio 33.x** (tepatnya terhadap SDK
**OBS 33.0.3**, patch stabil terbaru di seri 33.0 — ABI-nya sama
dengan OBS 33.0.1 yang dipakai Andrianto).

Kenapa di-update dari OBS 31? DLL hasil build OBS 31.1.1 tidak
muncul di OBS 33.0.1 padahal sudah ditaruh di
`%APPDATA%\obs-studio\plugins\obs-voice-changer\bin\64bit\`.
Di OBS 33, cara OBS memuat plugin dirombak total:

- Plugin pihak pertama dipindah ke folder `core`, plugin pihak
  ketiga punya lokasi dan struktur folder baru.
- Lokasi/struktur lama masih di-load sebagai **Legacy** sampai
  OBS 34.0, tapi tidak lagi disarankan.
- Build Windows OBS 33 memakai **Visual Studio 2026 dan
  Windows SDK 26100** (bukan lagi VS 2022 / SDK 22621).
- Versi API libobs naik dari 31.1.1 ke **33.0.3** — karena itu
  plugin harus di-build ulang terhadap SDK OBS 33; API audio
  yang dipakai (`filter_audio`, `OBS_SOURCE_TYPE_FILTER`) sama
  di OBS 33.
- OBS 33 juga membaca file **`data/manifest.json`** (baru) untuk
  nama dan versi plugin di Plugin Manager. File itu sudah ada
  di project ini.
- Satu hal yang ditemukan dari kode OBS 33: kalau folder `data`
  plugin tidak ada, OBS **diam-diam melewatkan** plugin itu
  tanpa error. Jadi jangan pernah copy DLL-nya saja — selalu
  copy satu folder plugin lengkap beserta `data/`-nya.

> ⚠️ **DLL lama hasil build OBS 31 jangan dipakai lagi di OBS 33.**
> Hapus folder plugin lama, lalu install DLL baru hasil build
> OBS 33 (lihat "Cara install" di bawah). DLL lama dan DLL baru
> sama-sama bernama `obs-voice-changer.dll`, jadi gampang
> tertukar — cek tanggal/commit artifact-nya di GitHub Actions.

CI di repo ini sekarang **hanya build Windows x64**. Job Ubuntu di
run Actions #1 gagal di `ubuntu-24.04`; kemungkinan besar karena
PPA `obs-studio` di Ubuntu 24.04 tidak lagi cocok dengan OBS 33
(OBS 33 hanya mendukung Ubuntu 26.04 ke atas) — log lengkapnya
butuh auth GitHub, jadi penyebab pastinya tidak bisa diverifikasi
dari sini. Job macOS ikut tercancel karena itu. Supaya run tidak
merah gara-gara platform yang tidak dipakai, job macOS dan Ubuntu
dihapus dari CI; preset lokal `macos` / `ubuntu-x86_64` di
`CMakePresets.json` tetap ada untuk build lokal.

## Mesin baru v2: WSOLA (pengganti delay-line)

**Versi 2 ini mengganti total mesin suaranya.** Mesin lama
(delay-line 2 grain + Hann, window 20 ms, tanpa FFT) terdengar
robotik untuk suara manusia — Andrianto mencoba preset +9/+6,
+3/+3, +1/-4, semuanya tetap "sangat terasa robotik, tidak ada
sentuhan suara cempreng imut". Tweaking preset tidak menyelesaikan
itu, karena sumber robotiknya adalah mesinnya sendiri: grain
dipotong di posisi tetap setiap 20 ms tanpa memperhatikan fase
gelombang, jadi muncul diskontinuitas berkala (subharmonik kuat di
F0/2) dan kesan metalik/grainy. Ditambah modulasi AM dan mix
dry+wet yang tertunda 20 ms (comb filter), hasilnya makin robot.

Mesin baru memakai **WSOLA (Waveform Similarity Overlap-Add)**:

```
pitch × r  =  stretch durasi × r (pitch tetap)
              lalu resample r kali lebih cepat
              (pitch × r, durasi kembali normal)
```

Setiap grain dicari posisinya dengan korelasi silang terhadap
kelanjutan natural grain sebelumnya, lalu di-overlap-add dengan
window Hann — sambungan grain mengikuti fase gelombang. Tidak ada
phase blurring seperti phase vocoder, tidak ada potongan di posisi
sembarangan seperti delay-line. WSOLA "simple, cheap and good for
speech", dan dipakai justru saat latensi phase vocoder tidak bisa
diterima. Formant ikut bergeser bersama pitch (seperti tape) —
untuk suara imut itu yang diinginkan: rongga suara terdengar lebih
kecil. Tidak ada lagi modulasi AM robot, tidak ada echo.

### Kenapa WSOLA menang atas kandidat lain?

| Kandidat | Penilaian |
|---|---|
| **WSOLA (dipilih)** | Time-domain, tanpa FFT, tanpa pitch detection, murni C, tanpa dependensi. Bagus untuk speech monofonik, latensi ~65 ms, CPU ~1,8% satu core. Grain dicari lewat korelasi, jadi sambungan halus. |
| PSOLA | Paling natural untuk speech monofonik, tapi butuh pitch detection yang robust — rapuh kalau pitch tidak stabil, ada noise, atau suara tidak bersuara (konsonan, desis). |
| Signalsmith Stretch (phase vocoder STFT) | Kualitas bagus untuk musik polifonik, tapi STFT menimbulkan metallic ringing / phase blurring pada speech, blok default 120 ms (latensi besar), butuh C++ + dependensi header. |

### Bukti terukur: mesin baru vs mesin lama

Diukur di VM Linux ini dari sinyal speech-like (harmonik F0 180 Hz,
envelope formant 500/1500/2500 Hz) dan dari audio video user
(CapCut 14,8 detik, contoh asli 21 detik), diproses offline
blok 480 sampel seperti OBS:

| | Mesin lama (delay-line) | Mesin baru (WSOLA) |
|---|---|---|
| Sine 440 Hz → Cute Droid (target ~698 Hz) | ~488 Hz | **698 Hz** |
| Sine 180 Hz → Cute Droid (target ~285 Hz) | — | **286 Hz** |
| Sine 440 Hz → Chipmunk (target ~698 Hz) | ~653 Hz | **698 Hz** |
| Sine 440 Hz → Alien (target ~587 Hz) | — | **588 Hz** |
| Speech 180 Hz → Cute Droid | pitch terukur **119 Hz** (autocorrelation terkunci ke subharmonik!) | **286 Hz** |
| Speech 180 Hz → Chipmunk (target 286 Hz) | pitch terukur **159 Hz** | **286 Hz** |
| Speech 180 Hz → Alien (target ~240 Hz) | — | **240 Hz** |
| Rasio subharmonik (F0/2 vs F0), sine | 0,24 di +9; 0,06 di +3 | **0,001** |
| Rasio subharmonik, speech Cute Droid | 0,104 | **0,002** |
| Tremolo (CV RMS blok-267) speech | 0,296 (dry: 0,205) | **0,238** (dry: 0,205 — hampir tidak ada tremolo tambahan) |
| Audio CapCut 210 Hz → Cute Droid (target ~250 Hz, saat preset masih +3) | — | **254 Hz**, centroid 1090 → 1197 Hz |
| Audio asli 195 Hz → Cute Droid (target ~232 Hz, saat preset masih +3) | — | **231 Hz**, centroid 1397 → 1505 Hz |
| Latensi (cross-correlation noise) | ~6 ms | **~61 ms** |

> Baris audio CapCut/asli di atas diukur saat Cute Droid masih
> +3/+3. Dengan preset baru +8/+8, targetnya menjadi ~333 Hz
> (dari 210 Hz) dan ~309 Hz (dari 195 Hz) — belum diukur ulang
> dari audio asli karena presetnya berubah atas permintaan user
> setelah tes dengar langsung.

### CPU dan latensi baru (jujur)

Diukur di VM Linux ini (CPU server, `-O2`, stereo 48 kHz, blok
480 sampel): **Cute Droid ~1,8% satu core, Chipmunk ~1,9% satu
core** untuk 100 detik audio. Target di task adalah <5% satu core
— tercapai, tapi ini **lebih berat dari mesin lama (~0,3%)**.
Di laptop Windows biasa, perkirakan ~2–4% satu core ditambah
overhead OBS sendiri. Kalau mau angka pasti di komputermu, lihat
Task Manager saat OBS streaming.

Latensi total mesin baru **~61 ms** (terukur lewat cross-correlation
noise), terdiri dari grain 40 ms + pencarian + resample. Pilihan
grain di panel: 40 ms (default, ~65 ms), 60 ms (~80 ms, lebih
halus), 80 ms (~100 ms, paling halus). Untuk live/streaming,
40 ms sudah cukup; latensi di bawah 150 ms masih nyaman buat
bicara, tapi kalau kamu main game kompetitif dan butuh suara
se-instant mungkin, ini trade-off yang sudah disetujui user:
sedikit lebih berat, yang penting suaranya sesuai.

### Yang dihapus di v2

- Preset Normal, Suara Berat, Robot, Deep Voice — **dihapus**.
  Hanya ada 4 opsi: **Cute Droid, Chipmunk, Alien, Custom (manual)**.
  (Preset Alien lama dari v1 ikut terhapus di v2, lalu ditambahkan
  lagi sebagai preset baru di v2.1 dengan definisi berbeda:
  Pitch +5, Formant −5 — lihat tabel preset.)
- Checkbox Robot (modulasi 50 Hz), Cute Droid AM (90 Hz), Echo —
  **dihapus**. Tidak ada lagi modulasi amplitudo robotik.
- Bug lama yang ikut diperbaiki: di mesin lama, pitch 0 + efek lain
  tetap lewat delay-line dan sine 440 Hz keluar acak 359–409 Hz.
  Di mesin baru, pitch 0 + formant 0 = passthrough bersih
  (output identik dengan input), dan pitch 0 + formant saja hanya
  tilt ke dry (frekuensi tetap ~440 Hz, terukur di test).

## Cara install (Windows, OBS 33)

**Lokasi yang disarankan (OBS 33, layout baru):**

1. Tutup OBS Studio.
2. Download hasil build OBS 33 (lihat "Cara mendapatkan DLL" di
   bawah), extract ZIP-nya. Di dalamnya ada folder
   `obs-voice-changer`.
3. Copy folder itu ke:
   ```
   C:\ProgramData\obs-studio\plugins\obs-voice-changer\
   ```
   sehingga strukturnya menjadi:
   ```
   C:\ProgramData\obs-studio\plugins\obs-voice-changer\obs-voice-changer.dll
   C:\ProgramData\obs-studio\plugins\obs-voice-changer\data\manifest.json
   C:\ProgramData\obs-studio\plugins\obs-voice-changer\data\locale\en-US.ini
   C:\ProgramData\obs-studio\plugins\obs-voice-changer\data\locale\id-ID.ini
   ```
   Perhatikan: di layout baru OBS 33 ini DLL-nya **langsung di
   folder plugin, di sebelah `data/`** — tidak ada lagi
   `bin\64bit\`. Artifact dari GitHub Actions sudah memakai
   layout ini, jadi tinggal extract dan copy foldernya apa adanya.
4. **Hapus dulu instalasi lama (penting):** kalau sebelumnya
   ada folder `obs-voice-changer` di
   `%APPDATA%\obs-studio\plugins\`, hapus folder itu supaya OBS
   tidak memuat DLL lama OBS 31. OBS akan melewatkan plugin
   lama kalau plugin baru sudah ter-load dari lokasi baru.
5. Buka OBS lagi.

> Catatan: kalau folder `C:\ProgramData\obs-studio\plugins\`
> belum ada, buat folder `obs-studio` lalu `plugins` di dalam
> `C:\ProgramData` secara manual. Folder `C:\ProgramData`
> biasanya tersembunyi — ketik saja path-nya di address bar
> File Explorer.

**Lokasi lama (Legacy, masih jalan sampai OBS 34):**
`%APPDATA%\obs-studio\plugins\obs-voice-changer\bin\64bit\obs-voice-changer.dll`.
Lokasi ini masih di-load OBS 33, tapi akan ditandai **Legacy**
di Plugin Manager dan **berhenti di-load di OBS 34**. Karena
itu jangan pakai lokasi ini untuk install baru — pakai
`C:\ProgramData\...` di atas. Lokasi lama di sini hanya
disebutkan supaya kamu tahu di mana DLL lama harus dihapus.

## Cara pakai

1. Di OBS, klik kanan source mikrofonmu → **Filters**.
2. Di bawah **Audio Filters**, klik **+** → **Voice Changer**.
3. Pilih **Preset** (slider langsung mengikuti preset),
   atau pilih Preset **Custom** lalu geser slider sendiri
   (langsung terdengar, tanpa restart OBS).
4. Bicara dan cek meter audio — suara yang keluar sudah berubah.
5. Kalau mau dengar suaramu sendiri saat bicara: di Audio Mixer,
   klik ikon gerigi di sebelah Mic → **Advanced Audio
   Properties** → kolom Mic, **Audio Monitoring** → **Monitor
   and Output**. Kalau tidak, efeknya hanya terdengar di hasil
   rekaman/stream, bukan live di headphone.

## Preset (hanya 4)

| Preset | Pitch | Formant | Keterangan |
|---|---|---|---|
| Cute Droid (ala CapCut) | +8 | +8 | Imut, cempreng, natural. Tanpa AM, tanpa echo. |
| Chipmunk / Anak Kecil | +8 | +4 | Cempreng tinggi, tetap halus. |
| Alien | +5 | −5 | Suara tinggi tapi gelap — timbre tidak wajar, terasa alien. |
| Custom (manual) | sesuai slider | sesuai slider | Pitch −12…+12, Formant −12…+12, Mix, Gain. |

Catatan: Cute Droid dan Chipmunk sekarang sama-sama Pitch +8 —
bedanya di Formant (+8 vs +4), jadi Cute Droid lebih terang /
lebih cempreng dari Chipmunk. Itu disengaja: setelah mencoba
mesin WSOLA, Andrianto merasa +8/+8 yang pas untuk Cute Droid.

Memilih preset langsung mengisi slider di panel sesuai nilai
preset. Selama Preset bukan **Custom**, nilai preset selalu
menang. Mau mengatur manual? Pilih dulu Preset **Custom
(manual)** — slider-nya sudah berisi nilai preset terakhir,
jadi kamu tinggal mengubah dari situ.

## Preset Cute Droid (ala CapCut)

Preset untuk meniru kesan filter **Cute Droid** di CapCut yang
biasa dipakai Andrianto. Diukur dari video CapCut-nya sendiri:
suara asli ~175–180 Hz, hasil CapCut konsisten ~200–220 Hz
(median ~212–219 Hz) = **+3 semitone**. Karena itu preset ini
awalnya pitch +3, formant +3.

**Tapi setelah mencoba mesin WSOLA, Andrianto meminta +8/+8.**
Alasannya: di mesin lama (delay-line), pitch +9 terdengar robotik
dan cempreng kasar karena subharmonik kuat (0,24). Di mesin
WSOLA yang halus, pitch +8 sudah tidak lagi robotik
(subharmonik ~0,001) — dan +8/+8 memberi kesan cempreng imut
yang dicari, yang tidak didapat dari +3/+3. Jadi nilai akhir
preset ini adalah pilihan user berdasarkan tes dengar langsung
dengan WSOLA, bukan lagi angka pengukuran CapCut mentah-mentah.
180 Hz → ~285 Hz, 440 Hz → ~698 Hz (terukur di test).

**Cara pakai:** di panel Filter, pilih Preset **"Cute Droid (ala
CapCut)"**. Selesai — tidak ada langkah lain.

**Setting manual yang setara** (lewat Custom):

| Properti | Nilai |
|---|---|
| Pitch | +8 semitone |
| Formant | +8 |
| Mix efek | 100% |
| Gain | 0 dB |
| Grain | 40 ms (default) |

## Preset Alien

Preset baru: pitch naik **+5** tapi formant turun **−5**.
Suara jadi tinggi, tapi rongga suaranya terdengar besar dan
gelap — kombinasi yang tidak wajar, jadi terasa "alien".
Berbeda jelas dari Cute Droid (+8/+8, terang) dan Chipmunk
(+8/+4, cempreng): pitch Alien lebih rendah, dan tilt-nya
negatif, bukan positif. Tanpa AM, tanpa echo — kesan aliennya
datang dari ketidakcocokan pitch vs formant, bukan dari
modulasi robot.

> ⚠️ **Catatan jujur:** ini masih **DSP (WSOLA), bukan AI voice
> conversion seperti CapCut**. CapCut memakai proses
> proprietary/AI yang tidak bisa ditiru 1:1 dengan DSP.
> Bedanya dengan mesin lama: pitch-nya sekarang akurat
> (Cute Droid 180 → 285 Hz terukur; Alien 440 → 588 Hz),
> subharmonik hampir hilang (0,001 vs 0,104), dan tidak ada
> tremolo robotik. Timbre-nya jauh lebih dekat ke CapCut, tapi
> **tidak akan identik 100%**. Kalau Cute Droid masih terasa
> terlalu terang, turunkan Formant ke +6 lewat Custom; kalau
> kurang imut, itu sudah di batas atas yang masih natural
> untuk WSOLA.

## Properti

| Properti | Rentang | Keterangan |
|---|---|---|
| Preset | daftar | Cute Droid, Chipmunk, Alien, Custom (manual) |
| Pitch | −12 s.d. +12 semitone | Naik = suara lebih tinggi, turun = lebih berat. Tanpa mengubah tempo bicara |
| Formant | −12 s.d. +12 | "Warna" suara: tilt tambahan (lihat batasan) |
| Mix efek | 0–100% | 0% = suara asli saja, 100% = efek penuh |
| Gain | −12 s.d. +12 dB | Volume akhir setelah efek |
| Ukuran grain | 40 / 60 / 80 ms | 40 ms = default (~65 ms latensi), 80 ms = paling halus (~100 ms) |

## Cara mendapatkan DLL

### Opsi A — GitHub Actions (disarankan, tanpa install apa-apa)

1. Buat repo GitHub baru, push semua isi folder ini ke branch `main`.
2. Buka tab **Actions** di repo → workflow **Build** sedang berjalan
   (atau klik **Run workflow**).
3. Setelah selesai (hijau), buka run tersebut → bagian **Artifacts** →
   download `obs-voice-changer-1.0.0-windows-x64-<commit>`.
4. Extract ZIP itu, lalu install seperti di "Cara install" di atas.
5. Kalau mau file release rapi: buat tag `1.0.0` dan push —
   workflow akan membuat draft release berisi installer ZIP.

### Opsi B — Build lokal di Windows

Butuh: **Visual Studio 2026** (workload "Desktop development with
C++", dengan Windows SDK **10.0.26100**), **CMake 3.28+**, **Git**.
OBS 33 memakai VS 2026 + SDK 26100 — preset `windows-x64` di
project ini sudah diubah ke sana, jadi **Visual Studio 2022 tidak
lagi cukup** untuk preset ini. Kalau di PC hanya ada VS 2022,
ganti generator di `CMakePresets.json` kembali ke
`Visual Studio 17 2022` dan aritektur ke
`x64,version=10.0.22621` di copy lokalmu (jangan di-commit),
tapi build itu belum tentu cocok dengan SDK OBS 33.

```powershell
git clone <url-repo-kamu>
cd obs-voice-changer
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
```

Hasilnya ada di:

```
build_x64\rundir\RelWithDebInfo\obs-voice-changer.dll
```

### Opsi C — Cek DSP saja (Linux, tanpa OBS)

Engine DSP-nya (`src/dsp.c`) tidak butuh OBS, jadi bisa dites
langsung di VM ini:

```bash
gcc -std=c17 -Wall -Wextra -O2 -I src src/dsp.c tests/test_dsp.c -lm -o /tmp/test_dsp
/tmp/test_dsp
```

Hasil di VM ini: **145 checks, 0 failures**. Test ini memeriksa
preset (hanya 4, yang lama ditolak), pitch naik/turun (frekuensi
terukur akurat: Cute Droid 440 → 698 Hz, Alien 440 → 588 Hz),
rasio subharmonik < 0,05, passthrough pitch 0 /
Mix 0 = identitas persis, formant saja tidak mengacaukan
frekuensi, stereo 44,1 kHz, dan stabilitas 100 blok berurutan.

## Troubleshooting

| Gejala | Kemungkinan penyebab & solusi |
|---|---|
| Plugin tidak muncul di daftar Filter | (1) DLL masih yang lama hasil build OBS 31 — hapus folder plugin lama di `%APPDATA%\obs-studio\plugins\obs-voice-changer\`, lalu install DLL baru hasil build OBS 33 di `C:\ProgramData\obs-studio\plugins\obs-voice-changer\`. (2) Struktur salah: di layout baru OBS 33, DLL harus di `...\obs-voice-changer\obs-voice-changer.dll`, di sebelah folder `data\` — bukan di `bin\64bit\` (itu layout lama). (3) Folder `data\` tidak ikut ke-copy — OBS 33 diam-diam melewatkan plugin kalau `data\` tidak ada; selalu copy satu folder plugin lengkap. (4) OBS belum di-restart setelah copy — tutup OBS dulu, baru buka lagi. (5) Pastikan DLL-nya Windows x64 hasil build OBS 33, bukan hasil build Linux. Kalau masih tidak muncul, cek log OBS (`Help → Log Files`) dan cari `voice-changer` / `Failed to load`. |
| Suara tidak berubah | Filter terpasang di source yang salah (bukan mic); atau **Mix efek 0%**; atau Pitch 0 + Formant 0 (passthrough). Coba preset Chipmunk + Mix 100%. Kalau mau dengar live, nyalakan Audio Monitoring (lihat "Cara pakai" no. 5) — tanpa itu efek hanya ada di rekaman. |
| Suara masih robotik | Pastikan DLL-nya **versi WSOLA (v2)** yang baru — DLL lama delay-line memang robotik dan tidak bisa diperbaiki dengan preset. Cek di panel: hanya ada 4 preset (Cute Droid, Chipmunk, Alien, Custom); kalau masih ada preset Robot / Normal / Deep Voice, itu DLL lama. Kalau sudah v2 tapi masih terasa robotik di pitch ekstrem, naikkan grain ke 60/80 ms. |
| Suara patah-patah | Naikkan grain ke 60/80 ms. Turunkan pitch mendekati 0. |
| Suara pecah / clipping | Turunkan **Gain**, atau turunkan volume mic di OBS. Plugin memotong sinyal di ±1.0 supaya tidak meledak. |
| Delay suara terasa | Itu latensi WSOLA (~65 ms di grain 40 ms). Turunkan grain ke 40 ms (default, paling kecil). Latensi di bawah 150 ms masih nyaman buat bicara. |
| OBS crash saat filter dihapus | Laporkan beserta log OBS (`Help → Log Files`). |

## Batasan — dibaca dulu, supaya tidak kecewa

1. **WSOLA, bukan AI voice conversion.** Suara diubah dengan
   time-stretch + resample dan overlap-add berbasis korelasi.
   Jauh lebih halus dari delay-line (subharmonik 0,002 vs 0,104;
   pitch akurat: Cute Droid speech-like 286 Hz vs 119 Hz
   terukur di mesin lama), tapi timbre-nya
   tidak akan identik 1:1 dengan filter AI CapCut.
2. **Formant bukan formant shifting spektral sungguhan.**
   Formant utama ikut bergeser bersama pitch lewat resample
   (tape-like) — itu yang memberi kesan imut. Slider Formant
   hanya tilt tambahan: negatif = lowpass (lebih gelap),
   positif = sedikit boost high (lebih terang).
3. **Latensi ~65 ms dan CPU ~1,8% satu core** (stereo 48 kHz,
   terukur di VM Linux; di laptop Windows perkirakan 2–4%).
   Ini trade-off yang disetujui user demi suara yang halus.
4. **Tidak ada noise suppression / AI.** Plugin ini hanya mengubah
   suara. Untuk noise, pakai filter Noise Suppression bawaan OBS.
5. **Mono/stereo sampai 8 channel.** Mic biasa mono/stereo —
   keduanya didukung.
6. **Sample rate 44,1 / 48 kHz** (mengikuti setting audio OBS).
   Sample rate lain di 8–192 kHz tetap diterima, tapi tidak dites.

## Kenapa tidak pakai Signalsmith Stretch / PSOLA?

- **Signalsmith Stretch** (phase vocoder STFT): kualitas bagus
  untuk musik polifonik, tapi STFT menimbulkan metallic ringing /
  phase blurring pada speech, blok default 120 ms (latensi besar),
  butuh C++ + dependensi header (signalsmith-linear). Dievaluasi
  dan sengaja **tidak dipakai**.
- **PSOLA**: paling natural untuk speech monofonik, tapi butuh
  pitch detection yang robust — rapuh kalau pitch tidak stabil /
  ada noise / konsonan. WSOLA tidak butuh pitch detection sama
  sekali.
- Jadi **tidak ada library pihak ketiga yang di-vendor** di repo
  ini — hanya kode plugin ini + template OBS, murni C.

## Struktur project

```
obs-voice-changer/
├── buildspec.json            # nama, versi 1.0.0, dependensi OBS 33.0.3 + obs-deps 2026-10-23
├── CMakeLists.txt            # build utama (tambah src/dsp.c + libm di Linux)
├── CMakePresets.json         # preset windows-x64 (VS 2026 + SDK 26100) / ubuntu-x86_64 / macos
├── README.md                 # ringkasan (Inggris)
├── README_ID.md              # dokumentasi ini
├── LICENSE                   # GPLv2 (dari template OBS)
├── data/manifest.json        # metadata plugin untuk OBS 33 (nama, id, versi)
├── data/locale/en-US.ini     # nama plugin (Inggris)
├── data/locale/id-ID.ini     # nama plugin (Indonesia)
├── src/
│   ├── plugin-main.c         # registrasi filter OBS, properti (4 preset), update, filter_audio
│   ├── plugin-support.h/.c.in# boilerplate template OBS
│   ├── dsp.h                 # API engine WSOLA
│   └── dsp.c                 # WSOLA time-stretch + resample, formant tilt, passthrough
├── tests/
│   └── test_dsp.c            # test mandiri DSP (tanpa OBS)
├── cmake/                    # sistem build template OBS (cmake/windows/helpers.cmake diubah: install layout baru OBS 33, DLL di folder plugin, bukan bin/64bit)
├── build-aux/                # script format template OBS
└── .github/
    ├── workflows/
    │   ├── build.yml         # workflow utama: push -> build Windows x64 (CI hanya Windows)
    │   ├── build-project.yaml# build Windows x64 saja (job macOS/Ubuntu dihapus, lihat header file)
    │   ├── check-format.yaml
    │   ├── dispatch.yaml
    │   └── pr-pull.yaml
    ├── actions/              # action build/package dari template OBS
    └── scripts/              # script build Windows/Ubuntu/macOS dari template
```

## Lisensi

- Plugin ini: **GNU General Public License v2** (lihat `LICENSE`),
  mengikuti template resmi OBS.
- Template build & workflow: dari
  [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate)
  (GPLv2).
- **Tidak ada library pihak ketiga yang di-vendor.** Signalsmith
  Stretch / Linear dan PSOLA sengaja tidak disertakan (lihat
  bagian di atas).

## Yang masih harus dilakukan user

1. Ganti `website` di `buildspec.json` (saat ini masih
   `https://example.com` dari template) dengan URL repo GitHub-mu,
   dan isi `email` kalau mau.
2. Push update ini ke GitHub repo **`VOICE-CHANGE-33`**
   (repo yang terakhir dipakai user — JANGAN repo lama
   `obs-voice-changer` atau `obs-voice-chang-33`),
   copy isi folder project ke root repo, commit, push,
   download DLL Windows x64 **yang baru** dari **Actions** —
   jangan pakai artifact lama.
3. **Hapus dulu** folder plugin lama, lalu install DLL baru di
   `C:\ProgramData\obs-studio\plugins\obs-voice-changer\`
   seperti di "Cara install". Tes di OBS 33 dengan mic asli:
   pilih preset Cute Droid, Pitch harus +8, Formant +8.
4. Kalau ada bug / suara aneh, catat preset + grain yang dipakai —
   info itu yang dibutuhkan untuk memperbaiki.

## Status build (jujur)

- ✅ Engine WSOLA: di-build dan dites di VM Linux ini
  (`gcc -std=c17 -Wall -Wextra`, 145 checks, 0 failures).
  Sine 440 Hz → Cute Droid 698 Hz, Chipmunk 698 Hz, Alien 588 Hz;
  speech 180 Hz → Cute Droid 285 Hz; subharmonik 0,001–0,002;
  CPU stereo 48 kHz ~1,8% satu core; latensi terukur ~61 ms.
- ✅ `src/plugin-main.c` + `src/dsp.c`: lolos cek sintaks
  terhadap header OBS 33.0.3 asli, tanpa warning.
- ✅ `buildspec.json` (OBS 33.0.3 + obs-deps 2026-10-23),
  `CMakePresets.json` (VS 2026 + SDK 26100) dan workflow
  (runner `windows-2025-vs2026`, CI hanya Windows): valid
  (JSON/YAML lolos validasi); `cmake -S . -B ...` di VM ini
  berjalan sampai tahap `find_package(libobs)` — lalu berhenti
  karena **libobs tidak terinstal di VM Linux ini**. Itu wajar,
  bukan error project.
- ❌ **DLL Windows WSOLA belum ada.** Butuh build di GitHub
  Actions setelah push update ini (runner Windows dengan
  VS 2026). Jangan menganggap plugin sudah bisa dipakai
  sebelum langkah itu selesai, dan jangan pakai lagi DLL lama
  (delay-line) — DLL lama dan DLL baru sama-sama bernama
  `obs-voice-changer.dll`.
