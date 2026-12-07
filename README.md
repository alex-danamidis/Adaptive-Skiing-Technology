# Adaptive Skiing Technology

AST recognizes spoken commands on a laptop and can send them to a wrist haptic unit through an instructor ESP32.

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

Host builds and tests were verified on Windows. macOS and Linux builds are unverified on this revision.

## Run

| Task | Windows PowerShell | macOS and Linux |
| --- | --- | --- |
| Live listening | `.\build\app.exe --listen --verbose` | `./build/app --listen --verbose` |
| One WAV file | `.\build\app.exe -f testWavs/goSampleTrained.wav` | `./build/app -f testWavs/goSampleTrained.wav` |

| Argument | Purpose |
| --- | --- |
| `--listen` | Use the default microphone. Requires an interactive terminal and microphone access. |
| `--verbose` | Show live predictions and command decisions. Live mode only. |
| `-f FILE`, `--file FILE` | Classify one WAV file. |
| `PATH` | A single positional file also works. Prefix a leading dash with `./`. |
| `-p PORT`, `--port PORT` | Enable serial output in either mode. Omit for dry run. |

Tap **Space** to start or stop listening and **Q** or **Ctrl+C** to exit. Sessions stop automatically after 30 seconds. Live predictions start after about one second. WAV mode requires canonical 16 kHz mono PCM16 with a 44-byte header. It uses the first second and zero-pads shorter clips.

Dispatch requires at least **90% confidence**. Noise or unrelated speech can trigger false commands, and valid commands can be missed. Live dry run can still speak commands. Use headphones to keep feedback out of the microphone. Linux speech uses `espeak-ng` or `spd-say`.

## Tests

| Windows PowerShell | macOS | Linux |
| --- | --- | --- |
| `mingw32-make -j 4 test` | `gmake -j 4 test` | `make -j 4 test` |

Run an individual suite by replacing `test` with its target.

| Target | Covers |
| --- | --- |
| `test_audio_inference` | PCM input, model windows, warm-up, reset, and SDK errors |
| `test_microphone_stream` | Simulated capture, queue faults, WAV loading, and live sessions |
| `test_commands` | Prediction selection, labels, and confidence validation |
| `test_haptics` | Serial mapping and connection errors, dry run, cooldown, and STOP bypass |
| `test_audio_filter` | Speech-band response, noise attenuation, and filter state |

For the optional physical microphone smoke test, build `test_microphone_stream` first. Then run `.\build\test_microphone_stream.exe --live` on Windows or `./build/test_microphone_stream --live` on macOS and Linux.

## Audio Tools

| Task | Windows PowerShell | macOS and Linux |
| --- | --- | --- |
| Replay | `.\build\replay_audio.exe testWavs/goSampleTrained.wav` | `./build/replay_audio testWavs/goSampleTrained.wav` |

Record to a new filename. `--duration-ms` accepts 1–10,000 ms and defaults to 1,000 ms. Replay compares unfiltered continuous and full-window inference in CSV. Pass one WAV and optionally use `--lead-ms N` to prepend silence. `--lead-ms 3000` by itself replays silence. Replay needs at least one second of audio, including inserted silence.

## ESP32 Setup

Install [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/) and use data USB cables. For runtime serial, use the instructor's **native ESP32-S3 USB** connector (USB CDC) and the wrist's **USB-to-UART** connector.

Run from the repository root. Replace the example ports with those from `pio device list`. Check again after flashing for the runtime ports. macOS typically uses `/dev/cu.*`. Linux uses ports such as `/dev/ttyACM0` or `/dev/ttyUSB0` and requires serial access.

```sh
pio device list
pio run -d instructor -e esp32-s3 -t upload --upload-port COM5
pio run -d wrists -e esp32-s3 -t upload --upload-port COM6
pio device list
```

Open the wrist and instructor monitors in separate terminals.

```sh
pio device monitor --port COM6 --baud 115200
pio device monitor --port COM5 --baud 115200
```

1. Send `t` in the wrist monitor and check both motors. Wait for the self-test to finish.
2. Once the instructor is ready, send `1`, `2`, `3`, and `4` individually. Check the wrist log and vibration for LEFT, RIGHT, STOP, and START.
3. Close the instructor monitor and keep the wrist monitor open. Run the GO fixture with the instructor port, for example `.\build\app.exe -f testWavs/goSampleTrained.wav -p COM5` or `./build/app -f testWavs/goSampleTrained.wav -p /dev/cu.usbmodem1101`. Check for START and vibration.

Use serial output only on an isolated bench. A successful serial write confirms local dispatch. Check the wrist log for receipt and the motors for vibration. Physical mic capture, speech, flashing, radio delivery, and vibration still need verification on the demo hardware.
