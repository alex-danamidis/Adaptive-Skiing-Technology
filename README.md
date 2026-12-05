# Adaptive-Skiing-Technology

The host application lives in `host/`, the standalone recorder and replay utility in `tools/`, and the host tests in `tests/`. The root Makefile puts host executables, objects, and linker response files under `build/` by default. Set `BUILD_PATH` to use a separate output directory, such as `make -j 4 BUILD_PATH=build/linux`. Use the same setting with `make clean` to remove that build's generated files and preserve recordings.

## Run Model For Prototype
```
make -j 4 // Number of cores used to make
./build/app -f path/to/wav/file // -f for a single .wav file
./build/app -d path/to/directory // -d for a directory of .wav files
```

## Run Unit Tests
```
make test_commands // tests command classification/validation
make test_haptics // tests haptic mapping/communication
```

## Record a microphone WAV

Build the standalone host recorder, speak one command during capture, then open the WAV with the existing app.

```sh
make record_mic
./build/record_mic mic-test.wav --duration-ms 1000
make -j 4
./build/app -f mic-test.wav
```

On Windows, use `mingw32-make` with the MinGW toolchain and run `./build/record_mic.exe` and `./build/app.exe`. Allow microphone access for your terminal if prompted. Leave off the app's serial-port option to use dry-run mode.

The recorder uses the default microphone and accepts durations of 1 to 10,000 milliseconds. The default is 1,000 milliseconds. It writes 16 kHz, mono, signed 16-bit PCM. A one-second output is 32,044 bytes, and the app should report 16,000 loaded samples without a sample-rate warning. Play the file back to confirm it contains the recorded speech.

Choose a new output filename in an existing directory. The recorder preserves existing files and reports success only after it publishes a complete WAV. An interrupted process may leave an `<output>.ast-recording` directory beside the destination. After confirming the recorder has exited, remove that directory before retrying the same name. On POSIX, the output filesystem must support hard links for publication without replacement.

## Listen continuously

```sh
make -j 4
./build/app --listen --session-ms 3000
./build/app --listen --session-ms 3000 --verbose
```

Use `mingw32-make` and `./build/app.exe` on Windows. Press Space to start or stop listening and Q or Ctrl+C to exit. Sessions return to the ready prompt at the time limit, which defaults to 10,000 ms. Predictions start after three warm-up slices. Live mode writes no WAV and rejects file paths and serial options.

By default, live mode shows session status, successful dry-run mappings, and errors. Add `--verbose` to see the winning label, confidence, and outcome on one line, plus cooldown diagnostics. `Accepted` marks a prediction eligible for dispatch. A separate `(dry run)` line shows the mapped byte. Live mode opens no serial connection.

Live mode validates the winner at the existing 75% threshold. Repeated valid predictions for the same command produce one event until a different valid command or a rejected prediction appears. Duplicate tracking resets with each session. The 1.5-second haptic cooldown persists across sessions, and STOP bypasses it. Events blocked by cooldown are dropped. The current model can still predict GO at high confidence on silence.

Tap Space and allow a quiet period between taps. Windows uses the system repeat delay plus a margin, with a 600 ms minimum and a fallback of about 1.1 seconds. The macOS and Linux quiet period is 600 ms. Quick taps may be ignored, and delayed repeats can still toggle listening in some terminals. Q and Ctrl+C bypass the quiet period. Input pressed during device startup or inference is handled when that operation returns.

Use the standalone fixed-duration recorder above when you need a training or debug WAV.

## Qualify continuous inference offline

```sh
make replay_audio test_audio_inference
./build/replay_audio --lead-ms 125 --gap-ms 250 --tail-ms 1000 testWavs/leftSampleTrained.wav testWavs/goSampleTrained.wav
./build/replay_audio --lead-ms 3000
```

Use `mingw32-make` and `./build/replay_audio.exe` on Windows. WAVs must decode natively to 16 kHz, mono, signed 16-bit PCM. The tool concatenates them in argument order and inserts the requested silence. A final partial slice is excluded. The output includes both native continuous predictions and overlapping full-window predictions, aligned by window-end sample. Redirect stdout to a CSV file to keep per-window labels, scores, and timing. Clip offsets and wall-time summaries go to stderr. The summary covers prediction calls, with warm-up calls reported separately in the CSV.

The first three native slices are warm-up. Compare the label sequences and command confidence at the existing 75% threshold, including repeated predictions across adjacent windows. A mismatch between the two paths warrants listening to the input and testing other slice offsets. Matching confidence scores are unnecessary.

For fresh recordings, use `record_mic` to capture one WAV with several different commands, one with the same direction spoken at different intervals, and one with quiet, ambient sound, and unrelated speech. Leave about a second of room sound before the first utterance and after the last. Note the intended utterance times and replay each WAV individually with `replay_audio <recording.wav>`.

## Verify shared microphone capture

```sh
make test_microphone_stream
./build/test_microphone_stream --live
```

Use `mingw32-make` and `./build/test_microphone_stream.exe --live` on Windows. The build target runs the automated capture and recorder tests with a simulated device. The separate `--live` invocation opens the default microphone, runs eight slices through the pass-through filter and continuous classifier, and stops. Expect three warm-up lines, predictions from slice four, and a sampled peak queue occupancy at shutdown. Talk during capture if you want to observe score changes. Labels are diagnostics. The smoke test opens no serial connection and writes no WAV.

Capture uses a queue sized for two model slices. Its occupancy is sampled before each read, so the reported peak can miss brief spikes between polls. An overrun ends the test so inference cannot continue across missing samples. Check delivery gaps and queue occupancy on each microphone backend you plan to use.

To check the shared recorder with a non-slice-aligned length, build `record_mic` and run `./build/record_mic fixed-333.wav --duration-ms 333` with a new output path. Expect 5,328 samples and a 10,700-byte WAV. Run the same command again to confirm the existing file is refused. To check the app separately, start and stop multiple `--listen` sessions, let one time out, and press Q during another. Predictions should stop with the session and each new session should warm up again.

