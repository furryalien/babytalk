# BabyTalk Scribe

Scribe listens to the room all the time. It picks out the stretches where someone is speaking, turns them into text with BabyTalk's Citrinet-256 model, and appends them to one text file per day:

```
# BabyTalk Scribe transcript, 2026-12-14, device "kitchen", local time UTC-0800
[07:12:03] the kettle is on did you see the post
[07:12:09] it came early today
```

Each line is stamped with the local time the speech started. A new file begins at local midnight. Everything runs on the device; no audio or text leaves it unless you ask.

Scribe comes in three forms, all built from the same C code:

| | What it is | Where transcripts go |
|---|---|---|
| **Firmware** (`firmware/`) | Waveshare ESP32-S3-CAM with its on-board ES7210 microphone | `transcripts/YYYY-MM-DD.txt` on the SD card |
| **Android app** (`android/`) | Transcribes with the phone's microphone, and can also copy the board's files over Wi-Fi | app storage, shareable from the app |
| **Host tool** (`host/`) | Linux CLI for WAV files or live `arecord`, plus the self-tests | `--out DIR` |

More documentation:

- [Android app guide](docs/ANDROID_APP.md): installing and using the app, and managing a board from it.
- [Changes](docs/CHANGES.md): what this branch adds to BabyTalk, design decisions, test status.

## Screenshots

![Phone app and board page while transcribing](docs/screenshots/overview.png)

These are from the Android emulator (Android 15), transcribing a test recording of Harvard sentences with the noisy int8 model and the dictionary. The text is the decoder's real output, mistakes included. The board screens and the board's web page are talking to `host/mock_board.py`, which serves the firmware's own page and API but isn't an ESP32. The firmware hasn't yet been run on a real board. Full-size images: [listening](docs/screenshots/android-listening.png), [notification](docs/screenshots/android-notification.png), [transcripts](docs/screenshots/android-transcripts.png), [a day file](docs/screenshots/android-transcript.png), [board status](docs/screenshots/android-board.png), [board live](docs/screenshots/android-board-live.png), [settings](docs/screenshots/android-settings.png), [board web page](docs/screenshots/board-web-page.png).

## Try it on your computer

`run.sh` builds whatever is needed and runs it. Transcripts go to `scribe/out/YYYY-MM-DD.txt`.

```bash
./run.sh test                  # self-tests (no model or microphone needed)
./run.sh mic                   # live transcription from this computer's microphone; Ctrl-C stops
./run.sh wav talk.wav          # transcribe a recording as if it were heard live
./run.sh wav talk.wav --start "2026-12-14 23:59:30"   # ...from this time: crosses midnight
./run.sh board                 # pretend board on port 8080 serving out/, to try the app's Board screen
./run.sh phone                 # build + install the app on a USB phone or running emulator, and open it
./run.sh firmware /dev/ttyACM0 # flash an S3-CAM with firmware + model, then show its log
```

You can change the defaults with environment variables:

- `MODEL=citrinet256_noisy_int8.mmrt` picks another model.
- `OUT=dir` sends the day files somewhere else.
- `CONFIG=scribe.cfg` uses the same settings file as the board.
- `KEEP_AUDIO=1` also saves a WAV for each stretch of speech.
- `TOKEN=…` and `PORT=…` apply to `board`.

Notes on the modes:

- **`mic`** records with `arecord`, `parecord` or sox `rec`, whichever is installed. Ctrl-C still writes the sentence that was in progress.
  - A meter shows the current level, the room's noise floor (`|`) and whether it hears speech.
  - A quiet room should read about −50 dB; speech should reach −30 to −15 dB.
  - If the room reads above −30 dB, the mic's gain is too high for speech to stand out, and the tool says so. Laptop mics with "mic boost" at maximum often do this: turn the boost down in `alsamixer` or `pavucontrol`.
- **`board`** sets up `adb reverse` when a phone is plugged in by USB, so the app can reach it at `127.0.0.1:8080`. On the emulator the address is `10.0.2.2:8080`.
- **`phone`** builds only the phone's ABI and the chosen model, so the build and install are quick.

## How it works

```
mic ─► energy VAD (seg.c) ─► audio ring ─► queue ─► Citrinet-256 (stt) ─► beam search + word LM ─► day file (tfile.c)
       noise floor, hang,      1M samples   32 slots    int8/int4 MMRT       (ctcdec.c, english.slm)   YYYY-MM-DD.txt
       pre-roll, 15 s cap                                                                             [HH:MM:SS] text
```

- **`core/seg.c`, the speech detector.**
  - It tracks the room's noise floor with minimum statistics: the quietest 100 ms over the last 4 s.
  - A stretch starts 10 dB above the floor and ends after 600 ms of quiet. Quiet means near the floor, or 22 dB below the stretch's own peak.
  - It keeps 300 ms of pre-roll.
  - Stretches longer than 15 s are cut at their quietest point.
- **`core/scribe.c`, the pipeline.**
  - The microphone thread only copies samples into a ring and runs the detector.
  - A worker thread transcribes finished stretches.
  - If the worker falls behind, stretches are dropped and the file records that, e.g. `(2 stretches of speech not transcribed: the transcriber fell behind)`, rather than letting the microphone stall.
- **`core/tfile.c`, the day files.** It picks the day file, writes the header, and stamps each line.
  - Until the clock has been set, lines go to `undated.txt` with times counted from power-on (`[+00:12:41]`).
  - With `keep_audio = 1`, each stretch is also saved as `YYYY-MM-DD/HHMMSS.wav`.
- **`core/ctcdec.c`, the decoder.** The model outputs a score for each of 256 word pieces every 80 ms.
  - Taking the top piece each time spells words the way they sound ("helllo", "prty").
  - Instead, a beam search keeps the 16 likeliest spellings. It scores each finished word with an English word-pair (bigram) language model, `lm/english.slm`, and penalises spellings that aren't words.
  - With no language model it falls back to the top-piece decoding.
- **`core/stt_port.c`** runs BabyTalk's model on the portable MMRT kernels, for the phone and host. The firmware uses `components/stt_engine` and the ESP32-S3 SIMD kernels instead.

The code follows pocket-tank's layout: one core compiled unchanged into every target, headless self-tests, and an APK built with the plain Android Gradle plugin and no AndroidX.

## Models

All four models in `../models/` work. **The default is `citrinet256_noisy_int8.mmrt`**: it is trained with background noise, and int8 makes markedly fewer errors than int4. The int4 versions are 5.7 MB instead of 9.3 MB and faster, which matters only on the board. The stock (non-noisy) models are better on clean, close-mic speech. All of them are English only.

Word error rate on two Harvard-sentence lists: 159 words, 8 kHz phone recordings, so harder than a good microphone. Lower is better:

| model | model's own spelling | with the dictionary (default) |
|---|---|---|
| noisy int8 (default) | 42.1% | **35.2%** |
| int8 | 37.7% | 34.6% |
| noisy int4 | 58.5% | 52.2% |
| int4 | 47.2% | 45.3% |

On clean speech the stock models win, as here. In noisy rooms the noisy ones do: babytalk's field recordings give noisy int8 33.8% and int8 51.5%, before the dictionary (`docs/MODELS.md`).

### The dictionary (language model)

`lm/english.slm` (2.5 MB) holds the 50,000 commonest English words and 250,000 word pairs. It was built with `lm/mklm.py` from LibriSpeech's public-domain 3-gram model (openslr.org/11, `3-gram.pruned.3e-7.arpa.gz`).

- On by default everywhere.
- Turn it off with `LM=none ./run.sh …`, `lm = 0` in `scribe.cfg`, or the checkbox in the app's Settings.
- It fixes misspellings and picks likelier words. It can't recover words the model never heard.
- Names and rare words the dictionary lacks are kept when the model is sure of them, but are more likely to be swapped for a common word.

| Target | How to choose |
|---|---|
| Firmware | `./flash.sh PORT MODEL`, or copy a `.mmrt` file to the SD card (root or `models/`) and set `model = name.mmrt` in `scribe.cfg`. The board installs it into flash on the next boot and remembers it. |
| Android | Settings → Model. All four models ship in the APK. **Import .mmrt** adds your own. |
| Host | `--model path.mmrt` |

## Firmware (Waveshare ESP32-S3-CAM)

The firmware needs ESP-IDF **v5.5.1**. `idf.sh` looks for it in `~/esp/esp-idf-v5.5.1`, or set `IDF_PATH`.

```bash
cd firmware
./flash.sh /dev/ttyACM0                               # build, flash app + noisy int8 model + dictionary
./flash.sh /dev/ttyACM0 citrinet256_noisy_int4.mmrt   # or another model
./idf.sh -p /dev/ttyACM0 monitor
```

Flash layout:

- the app (3 MB) at 0x10000
- the model partition (10 MB) at 0x310000
- the dictionary `lm` (2.9 MB) at 0xD10000

int8 should run at about 0.3 s per second of speech, against about 0.2 s for int4 (estimated from babytalk's int4 timings; not yet measured). If the minute-by-minute status line shows skipped stretches, flash a noisy int4 model instead.

### SD card

1. Format the card FAT32 and insert it.
2. On first boot the board writes `scribe.cfg` with defaults and a random `api_token`.
3. Edit the file on a computer, put the card back, and reset the board.

| Key | Default | |
|---|---|---|
| `device` | `scribe` | Name in file headers; the board answers at `<device>.local` |
| `wifi_ssid`, `wifi_pass` | empty | Wi-Fi for the clock and the app. Leave empty to stay offline. |
| `tz` | `UTC0` | POSIX time zone, e.g. `PST8PDT,M3.2.0,M11.1.0`, `CET-1CEST,M3.5.0,M10.5.0/3`. The app's **Set clock** fills this in from the phone. |
| `ntp` | `pool.ntp.org` | |
| `api_token` | random | Password for the HTTP API, and for the board's own Wi-Fi network |
| `model` | empty | A `.mmrt` file on the card to install (see Models) |
| `lm` | `1` | Check words against the English dictionary (see Models); `0` for the model's own spelling |
| `keep_audio` | `0` | `1` saves a WAV per stretch next to the transcript |
| `mic_gain` | `12` | ES7210 gain step, 0–14 |
| `onset_db` | `10` | How far above the room noise counts as speech. Raise it for a noisy room. |
| `hang_ms` | `600` | Quiet time that ends a stretch. Raise it if sentences get split. |
| `max_seconds` | `15` | Longest stretch before a cut |
| `min_db` | `-55` | Ignore anything quieter than this, however quiet the room |

### Network and clock

The S3-CAM has no battery-backed clock, so the time comes from Wi-Fi NTP or from the phone app.

- **With `wifi_ssid` set,** the board joins that network, syncs the clock, and advertises `_babytalk-scribe._tcp` over mDNS.
- **Without Wi-Fi, or with no address after 20 s,** the board opens its own network, `<device>-scribe`. The password is the `api_token`; the board's address is `192.168.4.1`. Connect the phone to that network and press **Set clock** in the app.

On the board's address:

- `/` is a small status page.
- The JSON API needs `Authorization: Bearer <api_token>`.

| Request | Does |
|---|---|
| `GET /api/status` | Clock, model, SD space, counters, room level, last line |
| `GET /api/files[?dir=YYYY-MM-DD]` | List of day files (or of a day's WAVs) |
| `GET /api/file?name=…&offset=N` | One file, from byte N. `X-File-Size` gives the full size, so syncs only fetch what's new. |
| `GET /api/live?after=N` | Lines written since line N |
| `POST /api/time` | `epoch_ms=…&tz=…`: set the clock |
| `POST /api/config` | `key=value`: change one `scribe.cfg` setting and save it |
| `POST /api/restart` | |

## Android app

The app's main screen has **Start listening**. Listening runs as a foreground service with a notification and a Stop button, so it carries on with the screen off. Below that is today's transcript.

- **Transcripts** lists the day files; each can be opened and shared.
- **Board** finds a board on the Wi-Fi with mDNS, or takes `host:port`. You paste in the board's `api_token`. From there you can:
  - check status
  - set the board's clock and time zone from the phone
  - copy its transcripts to the phone (WAVs optional)
  - change a setting
  - restart it
  - follow its lines live
- **Settings** has the model, the dictionary on/off, keep audio, device name, and the two detector settings that matter most (`hang_ms`, `onset_db`).

The phone's own transcripts are in `Android/data/org.babytalk.scribe/files/transcripts/`. Copies from a board go to `…/files/board/<device>/`.

### Build

The build needs JDK 17 (a full JDK, not a JRE), Android SDK 35, NDK 27.3.13750724 and CMake 3.31.6. Set `sdk.dir` in `android/local.properties`.

```bash
cd android
JAVA_HOME=~/.jdks/jdk-17.0.21.1+2 ./gradlew assembleRelease
```

The APK is written to `app/build/outputs/apk/release/app-release.apk`. With all four models and the dictionary it is about 34 MB.

| Option | Effect |
|---|---|
| `-PscribeModels=citrinet256_noisy_int8.mmrt` | Ship only these models (comma-separated). The first is the default. |
| `-PscribeAbis=arm64-v8a` | Build only these ABIs (default `arm64-v8a,armeabi-v7a`) |

- **Signing:** with no `keystore.properties`, the release is signed with the debug key, as in pocket-tank.
- **Version:** `versionName` and `versionCode` come from `SCRIBE_VERSION` in `core/scribe.h`.

## Host tool and tests

```bash
cd host
make check        # 46 self-tests under ASan + UBSan: detector, day files, config, pipeline, decoder
make              # builds scribe_host
./scribe_host --model ../../models/citrinet256_noisy_int8.mmrt --lm ../lm/english.slm --out out \
              --start "2026-12-14 23:59:30" talk.wav   # crosses midnight -> two day files
arecord -q -f S16_LE -r 16000 -c 1 | ./scribe_host --model ../../models/citrinet256_noisy_int8.mmrt --lm ../lm/english.slm --stdin --out out
python3 mock_board.py --dir out --token 0123456789abcdef --talk   # fake board API for testing the app
```

- WAV input can be at any sample rate.
- `--start` replays files as if heard live from that time.
- `--config` reads a `scribe.cfg`.
- `--keep-audio`, `--quiet` and `--stats` also work.
- `--lm none` decodes without the dictionary. `--beam`, `--alpha`, `--beta` and `--unk` tune the beam search; the defaults are in `core/ctcdec.c`.

## What has been tested, and what hasn't

- **Host:**
  - `make check` passes.
  - On real recorded speech, the detector produces roughly one sentence per line.
  - On one core of a laptop, transcription runs 13–22× faster than real time.
- **Android (Android 15 emulator, x86_64):**
  - The app starts, loads the model and runs the microphone service.
  - A test recording fed through the debug-only `test_wav` input produced the same day file as the host tool, with noisy int8 and the dictionary.
  - The Board screen against `mock_board.py`:
    - status works
    - setting the clock works
    - copying works, and a second copy fetches only the new bytes
- **Android, physical phone (Moto X Pure, Android 7.0, arm64):**
  - The release APK installs and starts. Listening runs as a foreground service with the noisy int8 model and the dictionary, and transcribes live speech from the phone's microphone (1.6 s of speech in 0.43 s).
  - The Board screen and long-running background listening have not been tried on a real phone.
- **Firmware:**
  - It builds cleanly with ESP-IDF 5.5.1 (app ~1 MB, 67% of its partition free), including the dictionary decoder and its `lm` partition.
  - It has **not yet been run on an S3-CAM.** Expect to check the SD-card pins (CLK 16, CMD 43, D0 44, 1-bit), the microphone gain and the real-time margin on first boot.
  - The status line it logs every minute shows queued and skipped stretches. If stretches are being skipped, use a noisy int4 model and a shorter `max_seconds`.

## Limitations

- **English only,** and accuracy is what a 10 MB on-device model gives: good enough to search and skim, not verbatim minutes. Expect words to be misheard, especially far from the microphone or with overlapping talk.
- **The phone app's time zone rules** come from Android's tz database, converted to a POSIX TZ string. A few zones can't be expressed that way:
  - Morocco: Java's data has no rules after 2026.
  - Chile: its start rule can't be written in POSIX form, and is off for a couple of days a year.
  - For these, set `tz` by hand.
- **The board's API is plain HTTP on your local network,** protected only by the token. Don't expose it to the internet.
- **Continuous recording of a room records other people.** Tell the people it may hear, and check what the law where you are says about recording conversations.
