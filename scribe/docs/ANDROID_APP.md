# BabyTalk Scribe for Android: user guide

BabyTalk Scribe turns what your phone's microphone hears into text, one file per day, with a timestamp on each line. It does this on the phone, with no account and no network. It can also manage a BabyTalk Scribe board (an ESP32-S3-CAM running the Scribe firmware) on your Wi-Fi: check it, set its clock, watch what it hears, and copy its transcripts to the phone.

![Phone app while transcribing](screenshots/overview.png)

The screenshots come from the Android emulator. The board screens in them are talking to `host/mock_board.py`, a stand-in for the board, not a real ESP32.

## Contents

- [What you need](#what-you-need)
- [Install](#install)
- [Listening](#listening)
- [Transcripts](#transcripts)
- [Working with a board](#working-with-a-board)
- [Settings](#settings)
- [Where the files are](#where-the-files-are)
- [Getting better transcripts](#getting-better-transcripts)
- [Troubleshooting](#troubleshooting)
- [Privacy](#privacy)

## What you need

- Android 8.0 (API 26) or later, on an arm64 or 32-bit ARM phone. x86_64 builds are for the emulator.
- About 60 MB of storage: 34 MB for the app, and room to unpack the speech model on first start.
- English speech. The models understand English only.

## Install

**From a build:** copy `app-release.apk` to the phone and open it. You may need to allow installs from your file manager or browser.

**From a computer with the phone on USB** (USB debugging on):

```bash
cd scribe
./run.sh phone
```

`run.sh phone` builds the app for that phone with the default model, installs it, grants the microphone and notification permissions, and opens it. If more than one phone or emulator is connected, it lists them; pick one with `ANDROID_SERIAL=<serial> ./run.sh phone`.

To build the full APK yourself, see [Android app → Build](../README.md#build) in the Scribe README.

## Listening

![Main screen while listening](screenshots/android-listening.png)

1. Press **Start listening**.
2. The first time, Android asks for two permissions:
   - **Microphone**, which the app needs to work.
   - **Notifications**, for the "Listening and transcribing" notification.
3. The first start takes a few seconds longer while the app copies the speech model out of itself.

While it listens, the screen shows:

- **The status line:** what it's doing and which model is in use, e.g. `Listening · citrinet256_noisy_int8.mmrt (int8, 9.3 MB) + dictionary`.
- **Levels:**
  - `room` is the room's background noise.
  - `now` is the current sound level.
  - `● speech` appears while it hears speech.
  - A quiet room reads about −50 dB.
- **Counters:**
  - `lines` is how many lines it has written today.
  - `without words` counts stretches of sound it heard but found no words in (a door, a cough).
  - `queued` is speech waiting to be transcribed.
  - `last` is how long the last stretch was and how long it took to transcribe.
- **Today's transcript,** updated as each line is written.

A line is written when the speaker pauses, about 0.6 s after speech stops. Long speech is cut into lines of at most 15 s.

**It keeps listening when you leave the app or turn the screen off.** It runs as a foreground service with a notification:

![Notification](screenshots/android-notification.png)

The notification shows the latest line. **Stop** in the notification, or **Stop listening** in the app, ends it. It does not start again by itself after the phone restarts.

## Transcripts

![Transcripts list](screenshots/android-transcripts.png) ![A day's transcript](screenshots/android-transcript.png)

**Transcripts** lists the day files, newest first:

- **This phone:** what the phone itself heard.
- **Board: \<name\>:** one section for each board you have copied from.

Tap a day to read it. **Share** sends the text file to any app (email, Drive, a messaging app).

Each file looks like this:

```
# BabyTalk Scribe transcript, 2026-12-13, device "kitchen phone", local time UTC-0800
[20:04:32] the birch canoes led on the smooth plan
[20:04:36] glow the sheet to a dark blue background
```

- The first line says which day and device the file is from, and the time zone.
- Each line starts with the local time the speech began.
- A new file starts at local midnight.
- Only text is kept, unless you turn on **Also keep the audio** in Settings.

## Working with a board

![Board status](screenshots/android-board.png) ![Board live lines](screenshots/android-board-live.png)

A Scribe board writes its own transcripts to its SD card. **Board** lets you reach it from the phone.

### Connect

1. Put the phone on the same network as the board.
   - If the board has `wifi_ssid` set in `scribe.cfg`, that's your Wi-Fi.
   - If it doesn't, or it can't join, the board makes its own network called `<device>-scribe`. Its password is the board's `api_token`, and the board's address on it is `192.168.4.1`.
2. Open **Board**. Boards found on the network appear as **Found: \<name\> at \<address\>**; tap one. Otherwise, type the address, e.g. `192.168.1.23` or `scribe.local`.
3. Type the board's `api_token`. It's in `scribe.cfg` on the board's SD card, and the board prints it on its serial console when it starts.
4. Press **Status**. The app remembers the address and token.

### What you can do

| Button | Does |
|---|---|
| **Status** | Shows the board's name and version, whether it's listening, whether its clock is set, its model, SD card space, line counts, room level and last line. |
| **Set clock** | Sets the board's clock and time zone from the phone. The board has no battery-backed clock, so do this after power-up if it has no internet for NTP. Until the clock is set, the board writes to `undated.txt`. |
| **Copy transcripts** | Copies the board's day files to the phone. It fetches only what's new since the last copy, so it's quick to repeat. Tick **Also copy recordings** to fetch WAVs too, if the board keeps audio. |
| **Change a setting** | Sends one `key = value` line to the board's `scribe.cfg`, e.g. `keep_audio = 1` or `onset_db = 12`. The time zone applies at once; Wi-Fi, model, microphone and speech-detection settings apply after **Restart board**. |
| **Restart board** | Restarts the board. |
| **Live** | Tick **Show the board's lines as it writes them** to follow the board as it transcribes. |

The board also has its own web page. Open its address in any browser on the same network and enter the token to see status, the day files and live lines:

![The board's web page](screenshots/board-web-page.png)

## Settings

![Settings](screenshots/android-settings.png)

| Setting | What it does |
|---|---|
| **Speech model** | Which model transcribes. The APK carries four (see below). Changes apply the next time listening starts. |
| **Import a model (.mmrt)…** | Adds a BabyTalk `.mmrt` model from a file on the phone. |
| **Check words against an English dictionary** | On by default. The app picks the likeliest real words and word pairs instead of spelling out what it heard. This roughly halves misspellings. Turn it off to see the model's raw output. |
| **Also keep the audio of each line** | Saves a WAV of each stretch of speech beside the day file. Off by default; audio takes about 2 MB a minute. |
| **Name in transcript headers** | The device name written at the top of each day file. |
| **Pause that ends a line** | How long a pause, in ms, ends a line (600). Raise it if sentences get split in two. |
| **How far above the room's noise counts as speech** | In dB (10). Lower picks up quieter voices but also more noise. Raise it in a noisy room. |

### The models

| Model | Size | Best for |
|---|---|---|
| `citrinet256_noisy_int8.mmrt` (default) | 9.3 MB | Ordinary rooms: TV, traffic, a café |
| `citrinet256_int8.mmrt` | 9.3 MB | Quiet rooms, speaking close to the phone |
| `citrinet256_noisy_int4.mmrt` | 5.7 MB | Faster and smaller, less accurate |
| `citrinet256_int4.mmrt` | 5.7 MB | Faster and smaller, less accurate |

On a phone, speed isn't a concern: even the int8 models transcribe many times faster than real time. Measured error rates are in the [Scribe README](../README.md#models).

## Where the files are

| What | Where |
|---|---|
| The phone's transcripts | `Android/data/org.babytalk.scribe/files/transcripts/YYYY-MM-DD.txt` |
| The phone's recordings (if kept) | `…/files/transcripts/YYYY-MM-DD/HHMMSS.wav` |
| Copies from a board | `…/files/board/<device>/` |

Connect the phone to a computer by USB (file transfer mode) to copy them. Newer Android versions hide `Android/data` from some file managers; **Share** in the app always works. Uninstalling the app deletes these files.

## Getting better transcripts

- **Put the phone near the people talking,** not in a pocket or bag. Distance is the biggest cause of errors.
- **Keep the default noisy int8 model and the dictionary on** unless you have a reason not to.
- **Overlapping speech, music and TV** confuse the model. It transcribes whatever is loudest.
- **Expect mistakes.** These are 10 MB on-device models: good for searching and skimming a day, not for verbatim minutes. Names and rare words are often replaced with common ones.

## Troubleshooting

| Problem | Try |
|---|---|
| "Scribe needs the microphone to listen" | Allow the microphone in Android Settings → Apps → BabyTalk Scribe → Permissions. |
| "The microphone is busy or unavailable" | Another app (a call, a voice recorder) is using it. Close that app and start again. |
| `● speech` never appears | Check `room` and `now`. If `now` doesn't move when you talk, the microphone isn't getting sound. If `room` is high (above −30 dB), the room is too loud: lower **How far above the room's noise counts as speech**. |
| Lines are cut mid-sentence | Raise **Pause that ends a line** to 800–1000 ms. |
| Many `without words` | Noises are being taken as speech. Raise **How far above the room's noise counts as speech** to 12–15. |
| Listening stops after a while | Some phones stop background apps to save battery. Set BabyTalk Scribe's battery use to **Unrestricted** in Android Settings → Apps. |
| The board isn't listed | mDNS doesn't cross every router. Type the address instead. |
| "the board refused the api_token" | Check the token against `scribe.cfg` on the board's SD card. |
| Board writes to `undated.txt` | Its clock isn't set. Press **Set clock**, or give it Wi-Fi for NTP. |

## Privacy

- Audio is processed on the phone and thrown away once it's transcribed, unless you turn on **Also keep the audio**.
- Nothing is sent anywhere. The app only uses the network to talk to a board you point it at, on your local network, over plain HTTP protected by the board's token.
- App data is excluded from Android backups.
- **Recording a room records other people.** Tell the people it may hear, and check what the law where you live says about recording conversations.
