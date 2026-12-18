# NestBox audio bridge patch (vine_pulse)

`aaudio_backend.cpp` here is Wayondroid's (`a45f80b`,
`app/src/main/cpp/audio/pulse/aaudio_backend.cpp`) with two NestBox changes.
`aaudio_backend.patch` is the diff against that upstream file for review.

## What it adds

1. **System-audio recording (playback path only).**
   A `WavRecorder` taps the AAudio *output* callback — exactly the PCM about to be
   played to the host speaker/headphones — and writes it to WAV on a dedicated
   writer thread (8 MiB ring buffer), so real-time playback is untouched.
   Because the tap is on the output path (`if (!input_)`), the microphone is never
   recorded: recordings contain only what the guest plays (e.g. other people's
   voices in a chat room), never the user's own uplink mic.
   - Files: `<guest rootless cwd>/rec/hello_YYYYMMDD_HHMMSS.wav` (48 kHz stereo S16).
   - `touch rec/STOP` finalizes the current WAV; removing `STOP` starts a new one.
   - The WAV header is re-written every ~5 s so a file stays playable even if the
     VM is killed abruptly. `VINE_REC=<path>` overrides the destination.

2. **Working microphone uplink.**
   The guest's record stream may request a format AAudio cannot open (e.g. S32LE,
   Pulse format 7). Upstream returned `AAUDIO_FORMAT_INVALID` and fell back to
   silence, so the far end heard nothing. Now the host mic is always opened as
   S16 with `AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION` (echo cancellation) and each
   callback converts S16 to the guest's requested sample format before pushing.

## Build

```
python -I scripts/fetch_engines.py          # other engine libs (prebuilt)
bash scripts/build_vine_pulse.sh <wayondroid-a45f80b-source> <ndk-r27c+>
```

This compiles the patched bridge and stages it as
`app/src/main/jniLibs/arm64-v8a/libvine_pulse.so`, overriding the prebuilt that
`fetch_engines.py` extracts. Rebuild the APK afterwards.

Only `aaudio_backend.cpp` differs from upstream; the other pulse sources are
unchanged.
