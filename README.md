# Adaptive Skiing Technology

AST classifies an instructor's microphone audio or WAV files with Edge Impulse. In a hardware bench test, the laptop sends WAV commands over USB serial to the instructor ESP32, which forwards them to the skier ESP32 over ESP-NOW.

## Build

Use C++17 and GNU Make 4.x from the repository root. Binaries go in `build/`.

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

Allow microphone access and use an interactive terminal. Tap Space to start or stop listening and Q or Ctrl+C to exit. Sessions default to 10 seconds. `--verbose` shows predictions and command decisions. Live mode defaults to dry run. Physical live output is for isolated bench testing only. The current model can predict GO with high confidence on silence.

Live speech reports a successful dry-run mapping or a completed local serial write. Skier receipt remains unverified. The microphone can pick up spoken feedback and classify it as a new command.

WAV mode accepts canonical 16 kHz mono PCM16. It runs dry unless you specify `-p PORT`.

## Tools and tests

```sh
./build/record_mic mic-test.wav --duration-ms 1000
./build/replay_audio testWavs/goSampleTrained.wav
make test_commands test_haptics test_audio_inference test_microphone_stream
```

Use a new output filename for recording. Replay compares continuous and full-window inference. Use your platform's Make command and executable suffix.

## Source files

- `host/main.cpp` runs live sessions and WAV inference. `microphone.*` captures audio, `audio_filter.*` passes it through, and `audio_inference.*` wraps the model.
- `host/keyboard_input.*` handles terminal input. `commands.*` validates predictions and `haptic_link.*` handles mappings and serial output.
- `tools/` contains the recorder, WAV writer, and replay utility. `tests/` contains host tests and `testWavs/` contains audio fixtures.

## Hardware bench

Connect both ESP32s with data USB cables, using the USB-to-UART connector if available. The firmware uses ESP-NOW channel 1 and serial at 115200, 8N1. Replace the example ports with the ones shown by `pio device list`.

```powershell
pio run -d instructor -e esp32-s3 -t upload --upload-port COM5
pio run -d wrists -e esp32-s3 -t upload --upload-port COM6
pio device monitor --port COM6 --baud 115200
.\build\app.exe -f testWavs\goSampleTrained.wav -p COM5
.\build\app.exe --listen --port COM5
```

Keep the skier monitor open in a separate terminal and close any instructor monitor before running the app. Look for `START` on the skier monitor, then check vibration separately.
