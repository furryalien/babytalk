# Changes: BabyTalk Scribe (branch `feat/scribe`)

This branch adds **BabyTalk Scribe**, an always-on transcriber built on BabyTalk's Citrinet-256 speech model. It listens to a room and writes what it hears to one text file per day, with a timestamp on every line. It runs on three targets from one shared C core:

- **ESP32 firmware** for the Waveshare ESP32-S3-CAM, writing to an SD card.
- **An Android app** that transcribes with the phone's microphone and also manages a board over Wi-Fi.
- **A Linux host tool** for WAV files and live microphone input, plus the self-tests.

Everything new lives in `scribe/`. The only change to existing BabyTalk code is a small, backwards-compatible hook in `components/stt_engine`.

- User documentation: [Scribe README](../README.md) and the [Android app guide](ANDROID_APP.md).
- Screenshots: [`screenshots/`](screenshots/).

## Summary

| Area | What's new |
|---|---|
| Speech detection | An energy-based detector with an adaptive noise floor cuts the audio into stretches of speech (`core/seg.c`). |
| Transcripts | One file per local day, `YYYY-MM-DD.txt`, with a header line and `[HH:MM:SS]` on each line. It rolls over at midnight and handles an unset clock (`core/tfile.c`). |
| Pipeline | The microphone thread never blocks. A worker transcribes, and if it falls behind, stretches are dropped and the drop is noted in the file (`core/scribe.c`). |
| Accuracy | A CTC beam search with an English word-pair language model replaces greedy decoding. Word errors fall by 6–7 points with the default model (`core/ctcdec.c`, `lm/english.slm`). |
| Default model | `citrinet256_noisy_int8.mmrt` everywhere. All four models can be chosen. |
| Firmware | SD card, Wi-Fi with NTP, fallback access point, mDNS, an HTTP API with a token, a status web page, install-a-model-from-SD, and flash partitions for the model and the dictionary. |
| Android | Android 7.0 and later. A foreground listening service, transcript browser and sharing, a board client (status, set clock, incremental copy, live lines, settings, restart), model import, and settings. |
| Tooling | `run.sh` for testing locally, a mock board for app testing without hardware, and 46 self-tests under ASan and UBSan. |

## Change to existing BabyTalk code

`components/stt_engine/stt_engine.h` and `stt_engine.c` gain an optional decoder hook:

```c
typedef int (*stt_decoder_fn)(void *ctx, const int8_t *y, int frames, int stride, int vocab_n, int exp,
                              const char *const *vocab, char *text, size_t cap);
void stt_engine_set_decoder(stt_decoder_fn fn, void *ctx);
```

- If no decoder is set, `stt_engine_run` decodes greedily exactly as before.
- If the decoder returns a negative value, for example when it runs out of memory, the engine falls back to greedy decoding.
- Existing users of `stt_engine` (the MicroPython and AtomVM firmwares, `stt/`) are unaffected.

The Scribe firmware uses it to run `ctc_beam` with the dictionary. The phone and host build call the same decoder directly from `core/stt_port.c`.

## New files

```
scribe/
├── README.md            what Scribe is, how to run, build, flash and configure it
├── run.sh               one script to test, transcribe, mock a board, install the app, flash
├── core/                shared C, compiled unchanged into every target
│   ├── seg.c/.h         speech detector (noise floor, onset, hang, pre-roll, 15 s cap)
│   ├── tfile.c/.h       day files, headers, timestamps, midnight rollover, undated.txt, WAVs
│   ├── cfg.c/.h         scribe.cfg parser and writer (shared by board and app)
│   ├── scribe.c/.h      pipeline: audio ring, queue, worker thread, stats
│   ├── stt_port.c/.h    BabyTalk model on the portable MMRT kernels (phone and host)
│   └── ctcdec.c/.h      CTC prefix beam search + word bigram language model
├── lm/
│   ├── mklm.py          ARPA language model → compact .slm image
│   ├── english.slm      50,000 words, 250,000 word pairs (2.5 MB)
│   └── README.md        where the language model comes from (public domain)
├── firmware/            ESP-IDF 5.5.1 project for the Waveshare ESP32-S3-CAM
│   ├── main/app_main.c  boot, ES7210 mic, model and dictionary setup, status log
│   ├── main/sdcard.c    SD card (SDMMC, 1-bit)
│   ├── main/net.c       Wi-Fi station, fallback access point, NTP, mDNS, time zone
│   ├── main/web.c       HTTP API and status page
│   ├── main/live.c      recent lines for /api/live
│   ├── main/model_install.c  install a .mmrt from the SD card into flash
│   ├── partitions.csv   app 3 MB, model 10 MB, lm 2.9 MB
│   ├── flash.sh         build and flash app, model and dictionary
│   └── idf.sh           finds ESP-IDF and runs idf.py
├── android/             the app (plain Android Gradle plugin, no AndroidX)
│   └── app/src/main/
│       ├── java/org/babytalk/scribe/  activities, service, board client, prefs
│       └── jni/scribe_jni.c           JNI bridge to the C core
├── host/
│   ├── scribe_host.c    CLI: WAV files or live stdin, level meter, gain warning
│   ├── selftest.c       46 self-tests
│   ├── mock_board.py    fake board: the firmware's real page and API, for testing the app
│   └── Makefile
└── docs/
    ├── ANDROID_APP.md   user guide for the app
    ├── CHANGES.md       this file
    └── screenshots/
```

## Design decisions

- **One core, three targets.** The detector, day files, config, pipeline and decoder are plain C with no platform calls. They are the same code on the ESP32, in the APK through JNI, and in the host tool. The host self-tests therefore cover the code the board and phone run. This layout, the headless self-tests, and the AndroidX-free Gradle build follow `furryalien/pocket-tank`.
- **Text first.** Only text is kept by default. Audio is optional (`keep_audio`) because it takes about 2 MB a minute, against a few bytes a second of text.
- **Never block the microphone.** The audio thread only copies samples and runs the detector. When transcription can't keep up, the oldest work is dropped and the transcript says so, rather than losing audio silently or stalling.
- **Clock.** The S3-CAM has no battery-backed clock. Time comes from NTP when Wi-Fi is set up, or from the phone (**Set clock**), which also sends the time zone as a POSIX TZ string. Until then, lines go to `undated.txt` with times since power-on, so nothing is lost or misdated.
- **Reachable without a router.** If the board can't join Wi-Fi in 20 s, it opens its own network, `<device>-scribe`, protected by its `api_token`.
- **Incremental copy.** `/api/file?offset=N` and `X-File-Size` let the app fetch only the bytes added since the last copy.
- **Dictionary decoding.** Greedy CTC spells words by sound ("helllo", "prty"). The beam search keeps 16 candidate spellings, scores each completed word with a bigram language model, and penalises partial words that can't become dictionary words.
  - The `.slm` format is fixed little-endian arrays, so the firmware reads it in place from a memory-mapped flash partition and the phone `mmap`s it. Neither copies it into RAM.
  - The weights (alpha 0.5, beta 3.0, unknown-word penalty −10, beam 16) were tuned on Harvard sentences.
- **noisy int8 as the default.** In tests it made far fewer errors than noisy int4 (42% against 58% word error rate before the dictionary), for 3.6 MB more flash and an estimated 50% more compute on the board.

## Accuracy

Word error rate on two Harvard-sentence lists: 159 words, 8 kHz recordings. Lower is better.

| Model | Greedy | With the dictionary |
|---|---|---|
| noisy int8 (default) | 42.1% | 35.2% |
| int8 | 37.7% | 34.6% |
| noisy int4 | 58.5% | 52.2% |
| int4 | 47.2% | 45.3% |

The beam search adds about 0.16 s of compute per 33 s of audio on a laptop.

## Testing status

| Target | Tested | Not yet tested |
|---|---|---|
| Host | `make check`: 46/46 pass under ASan + UBSan. Live microphone transcription and WAV replay (including across midnight) work. | |
| Android | On the Android 15 emulator (x86_64): listening service, model and dictionary loading, the transcript matching the host tool's for the same recording, and every Board function against `mock_board.py`. On a Moto X Pure (Android 7.0): installs, listens and transcribes live speech with noisy int8 and the dictionary. | The Board screen against a real board; listening for hours in the background |
| Firmware | Builds cleanly with ESP-IDF 5.5.1. The app is about 1 MB, leaving 67% of its partition free. | **Has not run on an S3-CAM.** Check the SD-card pins, mic gain and real-time margin on first boot. |

## Known limitations and next steps

- **Run the firmware on real hardware.** Measure the int8 real-time factor and the beam search's cost on the ESP32-S3, and switch the default to noisy int4 if the board can't keep up.
- **Leave a phone listening for a day** and check that background listening survives the phone's battery management.
- English only. Accuracy suits searching and skimming, not verbatim minutes.
- The board API is plain HTTP on the local network, protected only by the token.
- The phone's time zone is converted to a POSIX TZ string. A few zones (Morocco, Chile) can't be expressed exactly that way; set `tz` by hand for those.
