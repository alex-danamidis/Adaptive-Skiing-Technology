# Adaptive Skiing Technology

AST recognizes spoken skiing commands from the computer's microphone. Inference runs on the computer by default or on the instructor ESP32-S3 in embedded mode. The instructor sends commands to the wrist haptic unit over ESP-NOW.

See [ARCHITECTURE.md](ARCHITECTURE.md) for an overview of the system architecture, processing pipelines, and module responsibilities.

## Build

Run host commands from the repository root. Use a C++17 toolchain and GNU Make 4.x. The model, miniaudio, and doctest are included.

**Windows.** Install [MSYS2](https://www.msys2.org/), then run this in its UCRT64 shell.

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-make
```

In PowerShell, adjust the UCRT64 path if needed.

```powershell
$env:Path = "C:\msys64\ucrt64\bin;$env:Path"
mingw32-make -j 4 app replay_audio
```

**macOS.** Run `xcode-select --install` if Command Line Tools are missing. Once installed, use Homebrew to install GNU Make and build.

```sh
brew install make
gmake -j 4 app replay_audio
```

**Ubuntu/Debian Linux**

```sh
sudo apt install build-essential
make -j 4 app replay_audio
```

Executables go in `build/`. To rebuild, run `mingw32-make clean`, `gmake clean`, or `make clean`, then repeat the build command. Add `BUILD_PATH=build/custom` to both commands for a custom output directory. Cleaning preserves recordings.

## Run

| Task | Windows PowerShell | macOS and Linux |
| --- | --- | --- |
| Desktop listening | `.\build\app.exe --listen --verbose` | `./build/app --listen --verbose` |
| Embedded listening | `.\build\app.exe --listen --embedded --verbose -p COM4` | `./build/app --listen --embedded --verbose -p /dev/cu.usbmodem1101` |
| One WAV file | `.\build\app.exe -f testWavs/goSampleTrained.wav` | `./build/app -f testWavs/goSampleTrained.wav` |
| WAV directory | `.\build\app.exe -d testWavs` | `./build/app -d testWavs` |

| Argument | Purpose |
| --- | --- |
| `--listen` | Use the default microphone. Requires an interactive terminal and microphone access. |
| `--embedded` | Run live inference on the instructor. Requires `--listen` and `--port`. |
| `--verbose` | Show host predictions or instructor slice decisions and timings. Live mode only. |
| `-f FILE`, `--file FILE` | Classify one WAV file. |
| `-d DIR`, `--dir DIR` | Classify lowercase `.wav` files in one directory without recursing. |
| `PATH` | A single positional file also works. Prefix a leading dash with `./`. |
| `-p PORT`, `--port PORT` | Select the instructor port. Omit in desktop modes for dry run. |

Tap **Space** to start or stop listening and **Q** or **Ctrl+C** to exit. Sessions stop automatically after 30 seconds. Live predictions start after about one second. WAV mode requires canonical 16 kHz mono PCM16 with a 44-byte header. It uses the first second and zero-pads shorter clips.

Directory mode reports each WAV and returns a nonzero exit status if any file fails. With a serial port, it waits two seconds after each WAV in place of the live cooldown.

Dispatch requires at least **90% confidence**. Noise or unrelated speech can trigger false commands, and valid commands can be missed. Say **GO** for the action logged as **START** on the wrist. Live dry run can still speak commands. Use headphones to keep feedback out of the microphone. Linux speech uses `espeak-ng` or `spd-say`.

## Tests

| Windows PowerShell | macOS | Linux |
| --- | --- | --- |
| `mingw32-make -j 4 test` | `gmake -j 4 test` | `make -j 4 test` |

Run an individual suite by replacing `test` with its target.

| Target | Covers |
| --- | --- |
| `test_voice_recognition` | PCM input, model windows, warm-up, reset, and SDK errors |
| `test_microphone_stream` | Simulated capture, queue faults, WAV loading, and live sessions |
| `test_commands` | Prediction selection, labels, and confidence validation |
| `test_haptics` | Serial mapping and connection errors, dry run, cooldown, and STOP bypass |
| `test_audio_filter` | Speech-band response, noise attenuation, and filter state |

For the optional physical microphone smoke test, build `test_microphone_stream` first. Then run `.\build\test_microphone_stream.exe --live` on Windows or `./build/test_microphone_stream --live` on macOS and Linux.

## Audio Tools

| Task | Windows PowerShell | macOS and Linux |
| --- | --- | --- |
| Replay | `.\build\replay_audio.exe testWavs/goSampleTrained.wav` | `./build/replay_audio testWavs/goSampleTrained.wav` |

Replay compares unfiltered continuous and full-window inference in CSV. Pass one WAV and optionally use `--lead-ms N` to prepend silence. `--lead-ms 3000` by itself replays silence. Replay needs at least one second of audio, including inserted silence.

## ESP32 Setup

Install [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/) and use data USB cables. For runtime serial, use the instructor's **native ESP32-S3 USB** connector (USB CDC) and the wrist's **USB-to-UART** connector.

Run from the repository root. Use `pio device list` before and after flashing to find the runtime ports for the app and monitor. macOS typically uses `/dev/cu.*`. Linux uses `/dev/ttyACM0` or `/dev/ttyUSB0` and requires serial access.

| Instructor target | Application modes |
| --- | --- |
| `esp32-s3` (original bridge and rollback) | Desktop listening, single WAV, or WAV directory **with `-p`**. The computer runs inference and sends command bytes. |
| `esp32-s3-embedded` (embedded inference) | `--listen --embedded -p PORT`. The computer streams microphone audio to the instructor. |

Desktop dry run needs no firmware or serial port. Both targets use the same wrist firmware. Run the upload command for your instructor target.

**Original bridge**

```sh
pio run -d instructor -e esp32-s3 -t upload --upload-port COM4
```

**Embedded inference**

```sh
pio run -d instructor -e esp32-s3-embedded -t upload --upload-port COM4
```

Upload the wrist firmware and check the ports again.

```sh
pio run -d wrists -e esp32-s3 -t upload --upload-port COM6
pio device list
```

Open the wrist and instructor monitors in separate terminals.

```sh
pio device monitor --port COM6 --baud 115200
pio device monitor --port COM4 --baud 115200
```

1. On an isolated bench, send `t` in the wrist monitor and wait for the two-motor self-test to finish.
2. With the bridge flashed, send `1`, `2`, `3`, and `4` individually in the instructor monitor. Check the wrist log and vibration for LEFT, RIGHT, STOP, and START.
3. Close the instructor monitor before opening its port in the app. For bridge testing, run the single-WAV example with `-p COM4` and check for START. For embedded testing, run the embedded listening example with the runtime port. Start with the wrist disconnected, check local dispatch in the app, then verify receipt and vibration with the wrist connected.
4. In embedded mode, check Space, Q, Ctrl+C, and USB disconnect. A fresh session should warm up again. Near a deadline, the app can end listening early to withhold authorization. The instructor can skip a pending repeat after cancellation. A packet already submitted to ESP-NOW cannot be recalled.

A desktop serial success means the computer wrote the command byte. An embedded `local ESP-NOW dispatch` means ESP-NOW accepted a send attempt on the instructor. Check the wrist log for reception and the motors for vibration.

## Verification

Windows builds and automated tests passed. Live Windows testing streamed hundreds of USB audio slices to the instructor, with local dispatch confirmed for all four commands and two sessions reaching the normal 30-second limit. An earlier run had a transfer timeout. End-to-end wrist reception and vibration, audible speech on the demo setup, and macOS and Linux behavior remain to be verified.
