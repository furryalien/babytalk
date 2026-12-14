#!/usr/bin/env bash
# Run BabyTalk Scribe on this computer, to try it out before (or without) a board.
#
#   ./run.sh test                   self-tests of the shared core (ASan + UBSan)
#   ./run.sh mic                    transcribe this computer's microphone, live (Ctrl-C stops)
#   ./run.sh wav FILE.wav ...       transcribe recordings as if heard live
#            [--start "2026-12-14 23:59:30"]   ...from this time (default: now)
#   ./run.sh board                  pretend to be a board on port 8080, serving out/, for the app
#   ./run.sh phone                  build the app, install it on a USB phone or emulator, open it
#   ./run.sh firmware [PORT]        flash a Waveshare S3-CAM and watch its log
#
# Transcripts go to scribe/out/YYYY-MM-DD.txt. Settings come from the environment:
#   MODEL=citrinet256_noisy_int4.mmrt   a file in ../models/ or any path (default noisy int8)
#   LM=none                             no dictionary: the model's raw spelling (default lm/english.slm)
#   OUT=dir                             where day files go (default scribe/out)
#   CONFIG=scribe.cfg                   VAD settings etc., as on the board's SD card
#   KEEP_AUDIO=1                        also save each stretch of speech as a WAV
#   TOKEN=..., PORT=8080                for `board`
#   ANDROID_SERIAL=...                  which phone/emulator, when more than one is connected
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
HOST="$HERE/host"
OUT="${OUT:-$HERE/out}"
MODEL="${MODEL:-citrinet256_noisy_int8.mmrt}"
LM="${LM:-$HERE/lm/english.slm}"
[ -f "$MODEL" ] || MODEL="$ROOT/models/$MODEL"
TOKEN="${TOKEN:-0123456789abcdef}"
PORT="${PORT:-8080}"

die() { echo "run.sh: $*" >&2; exit 1; }
usage() { sed -n '2,19s/^# \{0,1\}//p' "$0"; exit "${1:-0}"; }

build_host() {
    make -s -C "$HOST" scribe_host >/dev/null
}

host_args() {
    [ -f "$MODEL" ] || die "no model $MODEL"
    ARGS=(--model "$MODEL" --out "$OUT")
    if [ "$LM" != none ]; then
        [ -f "$LM" ] || die "no language model $LM (LM=none to go without)"
        ARGS+=(--lm "$LM")
    fi
    [ -n "${CONFIG:-}" ] && ARGS+=(--config "$CONFIG")
    [ "${KEEP_AUDIO:-0}" = 1 ] && ARGS+=(--keep-audio)
    return 0
}

# raw 16 kHz mono s16 from the default microphone, on stdout
capture() {
    if command -v arecord >/dev/null; then
        exec arecord -q -f S16_LE -r 16000 -c 1 -t raw
    elif command -v parecord >/dev/null; then       # PulseAudio / PipeWire without ALSA tools
        exec parecord --raw --format=s16le --rate=16000 --channels=1
    elif command -v rec >/dev/null; then            # sox, e.g. on macOS
        exec rec -q -t raw -r 16000 -c 1 -b 16 -e signed-integer -
    elif command -v ffmpeg >/dev/null && [ "$(uname)" = Darwin ]; then
        exec ffmpeg -loglevel error -f avfoundation -i ":0" -ac 1 -ar 16000 -f s16le -
    fi
    die "no way to record: install alsa-utils (arecord) or sox (rec)"
}

find_jdk() {
    local j
    for j in "${JAVA_HOME:-}" "$HOME"/.jdks/jdk-17* /usr/lib/jvm/*17* /usr/lib/jvm/*; do
        [ -n "$j" ] && [ -x "$j/bin/jlink" ] && { echo "$j"; return; }
    done
    die "need a full JDK 17 (with jlink); set JAVA_HOME"
}

find_adb() {
    command -v adb && return
    local sdk
    sdk="$(sed -n 's/^sdk.dir=//p' "$HERE/android/local.properties" 2>/dev/null || true)"
    for a in "$sdk/platform-tools/adb" "${ANDROID_HOME:-$HOME/Android/Sdk}/platform-tools/adb"; do
        [ -x "$a" ] && { echo "$a"; return; }
    done
    die "no adb: install Android platform-tools"
}

# one phone or emulator for adb: ANDROID_SERIAL, or the only one connected
pick_device() {
    [ -n "${ANDROID_SERIAL:-}" ] && return 0
    local devs
    mapfile -t devs < <("$ADB" devices | awk 'NR > 1 && $2 == "device" { print $1 }')
    case ${#devs[@]} in
    0) return 1 ;;
    1) export ANDROID_SERIAL="${devs[0]}" ;;
    *)
        echo "More than one phone or emulator is connected:" >&2
        "$ADB" devices -l | awk 'NR > 1 && $2 == "device"' >&2
        die "choose one, e.g. ANDROID_SERIAL=${devs[0]} ./run.sh $cmd"
        ;;
    esac
}

cmd="${1:-}"
[ $# -gt 0 ] && shift
case "$cmd" in
test)
    make -s -C "$HOST" check
    ;;

mic)
    build_host
    host_args
    mkdir -p "$OUT"
    echo "Listening. Lines appear here and in $OUT/$(date +%F).txt. Ctrl-C stops." >&2
    echo "(Speak normally. A line is written after about half a second of quiet.)" >&2
    capture | "$HOST/scribe_host" "${ARGS[@]}" --stdin --stats
    ;;

wav)
    [ $# -gt 0 ] || die "wav: give one or more .wav files"
    build_host
    host_args
    files=()
    while [ $# -gt 0 ]; do     # options may come anywhere; scribe_host wants them first
        case "$1" in
        --start) [ $# -ge 2 ] || die "--start needs \"YYYY-MM-DD HH:MM:SS\""; ARGS+=(--start "$2"); shift 2 ;;
        *) [ -f "$1" ] || die "no file $1"; files+=("$1"); shift ;;
        esac
    done
    [ ${#files[@]} -gt 0 ] || die "wav: give one or more .wav files"
    mkdir -p "$OUT"
    "$HOST/scribe_host" "${ARGS[@]}" --stats "${files[@]}"
    echo "Day files in $OUT:" >&2
    ls -1 "$OUT"/*.txt >&2 2>/dev/null || true
    ;;

board)
    mkdir -p "$OUT"
    ADB="$(find_adb 2>/dev/null || true)"
    if [ -n "$ADB" ] && pick_device && "$ADB" get-state >/dev/null 2>&1; then
        "$ADB" reverse "tcp:$PORT" "tcp:$PORT" >/dev/null
        where="127.0.0.1:$PORT (USB phone, via adb reverse)"
    else
        where="$(hostname -I 2>/dev/null | awk '{print $1}'):$PORT (same Wi-Fi), or 10.0.2.2:$PORT in the emulator"
    fi
    cat >&2 <<EOF
A pretend board is serving $OUT and making up a line every few seconds.
In the app: Board -> address $where, token $TOKEN
Then try Status, Set clock, Copy transcripts and Live. Ctrl-C stops.
EOF
    cd "$HOST"
    exec python3 -I mock_board.py --dir "$OUT" --token "$TOKEN" --port "$PORT" --talk
    ;;

phone)
    ADB="$(find_adb)"
    pick_device || die "no phone or emulator: plug in a phone with USB debugging on, or start an emulator"
    "$ADB" get-state >/dev/null 2>&1 || die "no phone or emulator: plug in a phone with USB debugging on, or start an emulator"
    export JAVA_HOME="$(find_jdk)"
    # build only the phone's ABI, and only the chosen model, so the APK builds and installs fast
    abi="$("$ADB" shell getprop ro.product.cpu.abi | tr -d '\r')"
    (cd "$HERE/android" && ./gradlew -q assembleDebug -PscribeAbis="$abi" -PscribeModels="$(basename "$MODEL")")
    "$ADB" install -r "$HERE/android/app/build/outputs/apk/debug/app-debug.apk" >/dev/null
    "$ADB" shell pm grant org.babytalk.scribe android.permission.RECORD_AUDIO 2>/dev/null || true
    "$ADB" shell pm grant org.babytalk.scribe android.permission.POST_NOTIFICATIONS 2>/dev/null || true
    "$ADB" shell am start -n org.babytalk.scribe/.MainActivity >/dev/null
    cat >&2 <<EOF
Installed and opened on the $abi device. Press "Start listening" and talk.
Its transcripts:  $ADB shell cat /sdcard/Android/data/org.babytalk.scribe/files/transcripts/$(date +%F).txt
Its log:          $ADB logcat -s Scribe
EOF
    ;;

firmware)
    p="${1:-/dev/ttyACM0}"
    [ -e "$p" ] || die "no board on $p: plug in the S3-CAM by USB, or give its port"
    "$HERE/firmware/flash.sh" "$p" "$(basename "$MODEL")"
    exec "$HERE/firmware/idf.sh" -p "$p" monitor
    ;;

-h|--help|help) usage ;;
"") usage 1 ;;
*) echo "run.sh: unknown command $cmd" >&2; usage 1 ;;
esac
