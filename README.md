# Adaptive Skiing Technology

AST classifies live microphone audio and WAV files with Edge Impulse. With serial output enabled, both modes send recognized command bytes over USB serial to the instructor ESP32, which forwards the commands to the skier ESP32 over ESP-NOW.

## Build

Use C++17 and GNU Make 4.x from the repository root. Model 1 is the default and puts executables in `build/`. Pass `MODEL=2` to build or test Model 2 in `build/model2/`.

For a custom output root, pass `BUILD_PATH=build/custom`. Outputs then go under `build/custom/model1/` or `build/custom/model2/`. Pass the same model and path to `clean` to remove that build's artifacts.

- Windows (tested): Use MSYS2 MinGW UCRT64 with its `bin` directory on `PATH` at build and run time. Run `mingw32-make -j 4 app record_mic replay_audio` and use `.exe` binaries.
- Linux (Ubuntu WSL build and tests verified): `make -j 4 app record_mic replay_audio`
- macOS (unverified): Use Xcode Command Line Tools and modern GNU Make. Run `gmake -j 4 app record_mic replay_audio`.

## Run

```sh
./build/app --listen
./build/app --listen --session-ms 3000 --verbose
./build/app -f testWavs/goSampleTrained.wav
./build/app -d testWavs
```

To build and run Model 2 with a WAV fixture:

```sh
make MODEL=2 app
./build/model2/app -f testWavs/goSampleTrained.wav
```

Both modes default to dry run. Add `-p PORT` to enable serial output. A recognized command needs at least 90% confidence. The models can predict commands incorrectly during silence, background noise, or unrelated speech.

For live mode, allow microphone access and use an interactive terminal. Tap Space to start or stop listening and Q or Ctrl+C to exit. Sessions default to 10 seconds. `--verbose` shows predictions and command decisions. Physical live output is for isolated bench testing only.

Live speech reports a successful dry-run mapping or a completed local serial write. Skier receipt remains unverified. The microphone can pick up spoken feedback and classify it as a new command.

WAV mode accepts canonical 16 kHz mono PCM16.

## Tools and tests

```sh
./build/record_mic mic-test.wav --duration-ms 1000
./build/replay_audio testWavs/goSampleTrained.wav
make test
make MODEL=2 test
./build/test_microphone_stream --live
```

The five host suites use vendored doctest v2.5.3. Individual make targets match the test executable names. Only the optional `--live` smoke test requires a microphone.

Use a new output filename for recording. Replay compares continuous and full-window inference. Use your platform's Make command and executable suffix.

## Source files

- `host/main.cpp` runs live sessions and WAV inference. `microphone.*` captures audio, `audio_filter.*` filters live audio, and `audio_inference.*` wraps the model.
- `host/keyboard_input.*` handles terminal input. `commands.*` validates predictions, `haptic_link.*` maps commands and handles serial output, and `speaker_feedback.*` speaks commands after successful local dispatch.
- `tools/` contains the recorder, WAV writer, and replay utility. `tests/` contains host tests and `testWavs/` contains audio fixtures.

## Hardware bench

Connect both ESP32s with data USB cables, using the USB-to-UART connector if available. The firmware uses ESP-NOW channel 1 and serial at 115200, 8N1. Replace the example ports with the ones shown by `pio device list`.

```powershell
mingw32-make MODEL=2 app
pio run -d instructor -e esp32-s3 -t upload --upload-port COM5
pio run -d wrists -e esp32-s3 -t upload --upload-port COM6
pio device monitor --port COM6 --baud 115200
.\build\model2\app.exe -f testWavs\goSampleTrained.wav -p COM5
.\build\model2\app.exe --listen -p COM5
```

Keep the skier monitor open in a separate terminal and close any instructor monitor before running the app. Look for `START` on the skier monitor, then check vibration separately.
