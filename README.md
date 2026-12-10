# Adaptive Skiing Technology

AST turns spoken skiing instructions into vibration cues on a skier’s wrist. In this bench MVP, a laptop supplies the microphone, controls, and speech feedback, while recognition can run on the laptop or the instructor ESP32-S3.

## Build and run

Run commands from the repository root in an interactive terminal with microphone access. The build uses a C++17 compiler and GNU Make. The model and host libraries are included.
Press **Q** or **Ctrl+C** to exit live listening before running the next terminal command.

The Windows build and automated suite are verified. A native macOS build ran with live microphone capture and embedded USB communication using HWCDC. TinyUSB has been bench-tested on Windows. The POSIX keyboard source compiled under Linux on WSL, and full Linux verification remains open.

### Windows

Install MSYS2, then install GCC and GNU Make once in its UCRT64 shell.

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-make
```

Run the following in PowerShell. Adjust the path if MSYS2 is installed elsewhere.

```powershell
$env:Path = "C:\msys64\ucrt64\bin;$env:Path"
mingw32-make -j 4 app replay_audio
.\build\app.exe --listen --verbose
mingw32-make -j 4 test
```

### Linux (Ubuntu/Debian)

```sh
sudo apt install build-essential
make -j 4 app replay_audio
./build/app --listen --verbose
make -j 4 test
```

### macOS

Install the Xcode Command Line Tools with `xcode-select --install` if needed. With Homebrew installed, use GNU Make.

```sh
brew install make
gmake -j 4 app replay_audio
./build/app --listen --verbose
gmake -j 4 test
```

## Usage

| Argument | Purpose |
| --- | --- |
| `--listen` | Start interactive listening on the default microphone. |
| `--embedded` | Run recognition on the instructor. Requires `--listen` and `--port`. |
| `--verbose` | Show live predictions or embedded slice results. Requires `--listen`. |
| `-p PORT`, `--port PORT` | Connect to the instructor. Omitting the port in desktop modes runs a dry run. |
| `-f FILE`, `--file FILE`, or `FILE` | Classify one WAV file. |
| `-d DIR`, `--dir DIR` | Classify lowercase `.wav` files in one directory, without recursion. |

Use the instructor’s native USB port for embedded listening. Its TinyUSB COM number may differ from its previous HWCDC or USB-to-UART port.

| Task | Windows PowerShell | Linux and macOS |
| --- | --- | --- |
| Desktop listening | `.\build\app.exe --listen` | `./build/app --listen` |
| Embedded listening | `.\build\app.exe --listen --embedded -p COM8` | `./build/app --listen --embedded -p /dev/ttyACM0` (Linux) |
| Single WAV | `.\build\app.exe -f testWavs/goSampleTrained.wav` | `./build/app -f testWavs/goSampleTrained.wav` |
| WAV directory | `.\build\app.exe -d testWavs` | `./build/app -d testWavs` |

For embedded listening on macOS, run `./build/app --listen --embedded -p /dev/cu.usbmodem1101`.

Embedded streaming has been bench-tested on Windows using TinyUSB CDC. USB audio streaming is temporary pending dedicated instructor microphone integration.

Tap **Space** to start or stop listening. **Q** or **Ctrl+C** exits. Sessions last up to 30 seconds. Say **left**, **right**, **stop**, or **go**. Live dry runs can still speak a command. Linux speech uses `espeak-ng` or `spd-say`.

WAV classification expects canonical 16 kHz mono PCM16 with a 44-byte header. It uses the first second and pads shorter clips with silence. Directory mode reports each file and returns a failure status if any file fails.

Run `./build/replay_audio testWavs/goSampleTrained.wav` on Linux or macOS, or `.\build\replay_audio.exe testWavs/goSampleTrained.wav` on Windows. Replay outputs CSV comparing unfiltered continuous and full-window inference. `--lead-ms N` prepends silence. Replay needs at least one second of audio, including any inserted silence.

## Firmware

Install PlatformIO Core. Flash the embedded instructor and the wrist through their USB-to-UART connectors. Run `pio device list` to identify the ports and substitute them in the examples.

Choose one instructor target.

- **Desktop listening or WAV classification with `-p`.** Upload the `esp32-s3` bridge with `pio run -d instructor -e esp32-s3 -t upload --upload-port COM4`.
- **Embedded listening.** Upload `esp32-s3-embedded` over USB-to-UART with `pio run -d instructor -e esp32-s3-embedded -t upload --upload-port COM5`. This target uses Arduino USB-OTG (TinyUSB CDC) with `espressif32@6.12.0` and Arduino ESP32 2.0.17. After flashing, connect the native USB port and run `pio device list` again for listening. The desktop app and embedded firmware must use matching protocol versions.

Both modes use the same wrist firmware.

```sh
pio run -d wrists -e esp32-s3 -t upload --upload-port COM6
```

## Documentation

See [ARCHITECTURE.md](ARCHITECTURE.md) for design, hardware, and test coverage. AST’s validation is limited to bench use. Operational skiing still requires validation.

The final MVP demo omits motors and substitute LEDs. The required haptic hardware was unavailable.
