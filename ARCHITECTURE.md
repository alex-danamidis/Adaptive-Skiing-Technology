# Adaptive Skiing Technology Software Architecture

This document describes the implemented software and firmware, the rationale for their design, and the scope of verification. Setup and operating instructions are in [README.md](README.md).

| Section | Topic |
|---|---|
| [1](#1-system-overview) | System overview and mode comparison |
| [2](#2-processing-pipelines) | Desktop, embedded and offline pipelines |
| [3](#3-repository-structure) | File structure and module reference |
| [4](#4-audio-capture-buffering-and-filtering) | Capture, ring buffer and noise reduction |
| [5](#5-voice-recognition-and-command-handling) | Model window, inference and command rules |
| [6](#6-sessions-and-communication) | Keyboard, serial, USB framing and authorization |
| [7](#7-wireless-communication-haptics-and-feedback) | ESP-NOW, wrist drivers and speech |
| [8](#8-technology-stack-and-embedded-integration) | Dependencies, build targets and acceleration |
| [9](#9-testing-and-verification) | Automated and physical verification |
| [10](#10-limitations-and-future-development) | Current limitations and future development |

## 1. System overview

Adaptive Skiing Technology (AST) converts an instructor's spoken skiing commands into vibration patterns on a skier's wrist haptic unit. The goal is to communicate directions and start/stop commands without relying on the skier's ability to hear or see the instructor.

The current implementation has three computing components.

- **Computer.** Supplies microphone capture, terminal controls, and spoken feedback. Desktop mode also runs recognition on the computer.
- **Instructor ESP32-S3.** Receives command bytes in bridge mode or raw PCM audio in embedded mode. The embedded firmware filters and classifies audio before the instructor transmits eligible commands over ESP-NOW.
- **Wrist ESP32-S3.** Receives wireless commands and drives two haptic motors through DRV2605L drivers.

The embedded implementation still depends on the computer for capture and command authorization. Standalone capture, controls, power, and feedback are future development areas.

### Two live execution modes

| Responsibility | Desktop mode | Embedded mode |
|---|---|---|
| Microphone, keyboard, spoken feedback | Computer | Computer |
| Audio filter, model inference, command selection | Computer | Instructor ESP32 |
| Duplicate suppression | Computer | Instructor ESP32 |
| Cooldown | Computer (`HapticLink`) | Instructor ESP32 |
| USB traffic | Single ASCII command byte per dispatch | PCM slices, session/control frames, decisions and confirmations |
| Wireless dispatch | Instructor ESP32 | Instructor ESP32, after computer authorization |
| Haptic patterns | Wrist ESP32 | Wrist ESP32 |
| Instructor firmware | `esp32-s3` (bridge) | `esp32-s3-embedded` |
| Computer-only dry run | Supported | Instructor required |

The desktop application supports both modes. The embedded build compiles the same filter, inference adapter, model export, and command rules for the ESP32. Each instructor mode uses its own firmware image. Both targets use the same wrist firmware and packet format.

## 2. Processing pipelines

### 2.1 Desktop inference (development and fallback)

```mermaid
flowchart TD
    subgraph PC["Computer"]
        A["Default microphone"] --> B["MicrophoneCapture and ring buffer"]
        B --> C["AudioFilter"]
        C --> D["Edge Impulse continuous inference"]
        D --> E["Command selection and validation"]
        E --> F["Duplicate check and HapticLink cooldown"]
        F --> G["Local dispatch or dry run"]
        G -->|Success| H["SpeakerFeedback"]
    end
    G -->|ASCII command byte over USB if a port is open| I["Instructor ESP32 bridge"]
    I -->|ESP-NOW packet| J["Wrist ESP32"]
    J --> K["DRV2605L drivers and motors"]
```

`main.cpp` parses `--listen` and calls `runListening()`, which owns the keyboard, microphone, serial link, and feedback objects. Space starts `listenSession()`. The session reads one complete audio slice, filters it, calls `classifySlice()`, and validates the top prediction. It checks whether the session is still active and capture is healthy before dispatching. `HapticLink::send()` applies the cooldown and writes the corresponding command byte. Feedback is started only after a successful local dispatch. With no serial port, `HapticLink` simulates dispatch (dry run), so the same live processing can be tested without hardware.

### 2.2 Embedded inference

```mermaid
flowchart TD
    subgraph PC["Computer"]
        A["Default microphone"] --> B["MicrophoneCapture and ring buffer"]
        B --> C["audio_stream sends PCM slices"]
        K["Check keyboard, capture and deadlines"]
        M["Receive local dispatch confirmation"] -->|Session still active| N["SpeakerFeedback"]
    end
    subgraph ESP["Instructor ESP32"]
        D["Decode and validate USB frame"] --> E["AudioFilter"]
        E --> F["Accelerated Edge Impulse inference"]
        F -->|Prediction available| G["Command validation, duplicate and cooldown checks"]
        G -->|Eligible command| H["Candidate"]
        F -->|Warm-up| R["Return slice status"]
        G -->|Rejected or suppressed| R
        L["Receive permit and recheck session"] --> P["ESP-NOW sender"]
    end
    C -->|Framed PCM over USB| D
    R -->|Status over USB| C
    H -->|Candidate over USB| K
    K -->|Permit over USB if authorized| L
    P -->|Local acceptance over USB| M
    P -->|ESP-NOW packet| W["Wrist ESP32"]
    W --> V["DRV2605L drivers and motors"]
```

`--listen --embedded -p PORT` selects `listenEmbeddedSession()` in `audio_stream.cpp`. The computer sends unfiltered PCM. `audio_processing.cpp` reconstructs the samples, runs the filter and model, applies command policy, and returns a result. Eligible commands require a permit before wireless dispatch. Warm-up, rejection, duplicate, and cooldown results complete the slice exchange directly. Only one slice is outstanding at a time.

The computer controls session authorization because it owns the microphone and keyboard. The instructor owns recognition and radio transmission. Both paths gate feedback on local dispatch, as described in [Section 7](#7-wireless-communication-haptics-and-feedback).

### 2.3 Offline model testing

`-f FILE` selects one WAV and `-d DIR` selects lowercase `.wav` files in a single directory. Both use full-window inference on the computer. `main.cpp` validates the canonical little-endian 44-byte WAV header, PCM format, channel count, bit depth, sample rate, block alignment, byte rate, and declared file sizes. It reads the first model window and zero-pads shorter nonempty input. File classification uses unfiltered PCM and the same confidence rule as live mode.

Directory mode treats recordings independently and replaces cooldown with a two-second wait after each attempted WAV when a serial connection is open. File errors produce a nonzero exit status. A valid file with a rejected prediction counts as processed. Optional serial output uses the bridge firmware. File modes omit duplicate suppression and spoken feedback.

The separate `replay_audio` utility compares continuous and full-window predictions and timings over aligned windows of prerecorded audio. It can prepend silence. It does not filter, dispatch, or stream to the ESP32.

## 3. Repository structure

```text
Adaptive-Skiing-Technology/
├── src/                              Desktop and shared C++ modules
│   ├── main.cpp                      Entry point, CLI, desktop session and WAV loader
│   ├── microphone.cpp / .h           Capture and bounded audio queue
│   ├── audio_filter.cpp / .h         Stateful speech-band filter and noise gate
│   ├── voice_recognition.cpp / .h    Edge Impulse adapter
│   ├── commands.cpp / .h             Prediction and command policy
│   ├── keyboard_input.cpp / .h       Terminal input and interrupts
│   ├── haptic_link.cpp / .h          Serial transport and desktop dispatch
│   ├── audio_stream.cpp / .h         Desktop side of embedded inference
│   ├── usb_protocol.h                Shared binary framing
│   └── speaker_feedback.cpp / .h     Laptop text-to-speech
├── instructor/
│   ├── platformio.ini                Bridge and embedded firmware targets
│   └── src/
│       ├── instructor.cpp             ESP-NOW sender and firmware entry point
│       └── audio_processing.cpp       Embedded session and inference controller
├── wrists/
│   ├── platformio.ini                Wrist firmware target and driver dependency
│   └── src/wrist.cpp                 Wireless receiver and haptic output
├── EdgeImpulse-AI-Model/             Generated model, metadata and inference SDK
├── third_party/                      Vendored miniaudio and doctest
├── testWavs/                         Canonical prerecorded WAV fixtures
├── tests/                            Five automated test suites
├── tools/
│   ├── replay_audio.cpp              Offline inference comparison utility
│   └── esp32_build_sources.py        Shared model and acceleration build rules
├── makefile                          Desktop application, tools and test builds
├── README.md                         Setup and operating instructions
└── ARCHITECTURE.md                   This document
```

`build/` and `.pio/` hold generated build outputs. The separate firmware projects supersede the root PlatformIO prototype, and `testWavs/` contains the canonical fixtures.

### Module reference

| File(s) | Main responsibility and entry points |
|---|---|
| [main.cpp](src/main.cpp) | `main()` selects modes and validates CLI options. `read_wav_file()` loads PCM and `classify_file()` runs offline recognition. `runListening()` manages Ready and Listening states and selects `listenSession()` or the embedded loop. |
| [microphone.h](src/microphone.h), [microphone.cpp](src/microphone.cpp) | `MicrophoneCapture` manages the default device and its sample-producing callback. `tryReadSlice()` retrieves a whole slice and `health()` exposes faults. |
| [audio_filter.h](src/audio_filter.h), [audio_filter.cpp](src/audio_filter.cpp) | `AudioFilter::process()` filters PCM in place while retaining state. `reset()` clears prior audio history. Shared by both live modes. |
| [voice_recognition.h](src/voice_recognition.h), [voice_recognition.cpp](src/voice_recognition.cpp) | `audioModelInfo()` exposes model metadata. `beginContinuousSession()`/`endContinuousSession()` own SDK state. `classifySlice()` and `classifyWindow()` produce validated model results and timings. |
| [commands.h](src/commands.h), [commands.cpp](src/commands.cpp) | `classifyCommand()` selects the highest score and `validateCommand()` checks the label and confidence. Shared helpers map bytes, suppress duplicate events, and define cooldown and STOP policy. |
| [keyboard_input.h](src/keyboard_input.h), [keyboard_input.cpp](src/keyboard_input.cpp) | `Keyboard::open()`, `read()` and `discardQueuedSpace()` manage interactive input, auto-repeat protection, quit signals and terminal cleanup. |
| [haptic_link.h](src/haptic_link.h), [haptic_link.cpp](src/haptic_link.cpp) | `HapticLink::open()` configures serial. `send()` handles desktop commands and cooldown. `readBytes()` and `writeBytes()` support the embedded binary protocol. |
| [audio_stream.h](src/audio_stream.h), [audio_stream.cpp](src/audio_stream.cpp) | `listenEmbeddedSession()` manages handshake, capture, slice transfer, deadlines, permits, feedback and teardown. Internal `UsbSession` sends and receives framed messages. |
| [usb_protocol.h](src/usb_protocol.h) | Shared message types, PCM size, session/sequence fields, CRC, escaping, encoder and incremental `Reader`. |
| [speaker_feedback.h](src/speaker_feedback.h), [speaker_feedback.cpp](src/speaker_feedback.cpp) | `SpeakerFeedback::speakCommand()` maps commands to fixed spoken phrases and launches OS speech asynchronously. |
| [instructor.cpp](instructor/src/instructor.cpp) | Arduino `setup()`/`loop()`, Wi-Fi channel and ESP-NOW peer configuration, packet construction, sequence numbering, bridge relay and shared wireless sender. |
| [audio_processing.cpp](instructor/src/audio_processing.cpp) | `beginEmbeddedUsb()` and `pollEmbeddedUsb()` initialize and service the embedded protocol. `handleFrame()` manages sessions, `processSlice()` runs recognition and policy, and `dispatchPending()` schedules authorized sends and repeats. |
| [wrist.cpp](wrists/src/wrist.cpp) | Initializes two haptic drivers, registers the receive callback, filters duplicate packets, translates commands into motor effects, and provides local bench controls. |
| [replay_audio.cpp](tools/replay_audio.cpp) | Decodes WAV audio with miniaudio, compares overlapping full-window predictions against continuous predictions, and writes CSV timings/scores. |
| [esp32_build_sources.py](tools/esp32_build_sources.py) | PlatformIO pre-build script adds shared source modules, the generated model, and the Espressif SDK port. It selects ESP-NN and ESP-DSP sources for accelerated builds. |
| [makefile](makefile) | Compiles C++17 desktop sources and model/SDK sources, links executables, runs tests, tracks dependencies, and selectively cleans known outputs. |
| [instructor/platformio.ini](instructor/platformio.ini), [wrists/platformio.ini](wrists/platformio.ini) | Configure the ESP32-S3 board, Arduino framework, flash and PSRAM options, and firmware dependencies. The embedded instructor target enables C++17 and acceleration. |
| [tests/](tests/) | Automated checks for recognition, capture and session handling, command rules, serial dispatch, and filtering (see Section 9). |

## 4. Audio capture, buffering and filtering

### 4.1 Audio format and buffer sizes

The application uses the model's 16 kHz, mono, signed 16-bit PCM format. Each frame contains one two-byte sample.

| Quantity | Size | Meaning |
|---|---:|---|
| Sample rate | 16,000 samples/s | One channel |
| PCM sample | 2 bytes | Signed range −32,768 to 32,767 |
| Slice | 4,000 samples = 8,000 bytes | 250 ms of new audio |
| Microphone ring buffer | 8,000 samples = 16,000 bytes | Two slices / 500 ms of queued audio capacity |
| Full model window | 16,000 samples = 32,000 bytes of PCM | One second of audio |
| Raw USB audio rate | 32,000 bytes/s | Four slices per second, excluding protocol overhead |

The microphone queue buffers newly captured audio until the consumer is ready. The Edge Impulse SDK maintains the rolling feature history separately. Copying the current slice to caller-owned storage frees queue space before filtering or transmission.

### 4.2 Microphone capture (`microphone.*`)

```mermaid
flowchart LR
    A["OS microphone"] --> B["Miniaudio callback producer"]
    B -->|Write and commit samples| C["Two-slice PCM ring buffer"]
    C -->|Read and commit 4000 samples| D["Session loop consumer"]
    D --> E["Desktop filter or USB streaming"]
    B -->|Latch fault| F["Session stops on error"]
    C -->|Overrun| F
```

Miniaudio manages the default microphone and delivers variable-size blocks through `captureCallback()`. The callback acquires each contiguous ring region with `ma_pcm_rb_acquire_write()` and publishes it with `ma_pcm_rb_commit_write()` after copying. Operations spanning the end of the ring continue at the beginning.

The miniaudio callback is the sole producer and the application thread is the sole consumer. `tryReadSlice()` returns `Pending` until a whole slice is available. It copies through `ma_pcm_rb_acquire_read()` and commits read regions so the producer can reuse them. The capture callback only transfers samples and reports faults.

If a callback cannot fit, the whole callback is rejected and an atomic `Overrun` fault is latched. Silently overwriting or skipping audio would break continuity of the classifier's input. Null input, unexpected device stoppage, rerouting, and interruption also latch a fault. `health()` distinguishes an active healthy stream from a fault or inactive device. The session checks health before using results.

`start()` allocates the ring once, resets it for each session and opens the device. `stop()` stops and uninitializes the device before resetting the queue, ensuring the callback cannot continue writing to discarded storage. The destructor also releases resources. The public class hides miniaudio-specific details in an `Impl` object.

A two-slice queue absorbs short scheduling variations but does not solve a sustained processing backlog. Embedded mode also stops if a complete additional slice is already queued after reading the current slice or before authorization. Both modes stop if no full slice arrives for two seconds. The 250 ms transaction budget is separate from the queue capacity.

### 4.3 Audio filtering (`audio_filter.*`)

`AudioFilter` performs two stages of noise reduction before live inference:

1. **Speech-band filtering:** cascades two high-pass biquads at 200 Hz and two low-pass biquads at 4,000 Hz (fourth-order Butterworth-style response on each side). This attenuates low-frequency rumble/DC and high-frequency hiss. Each biquad retains two previous inputs and outputs. Coefficients are calculated once from cutoff frequency, sample rate and Q values.
2. **Adaptive noise gate.** Estimates signal envelope and background noise using smoothed updates. The gain moves toward 1.0 when the envelope exceeds 2.5 times the estimated floor and toward 0.25 otherwise. Gradual attack and release avoid abrupt gain changes. The initial noise floor is 1,000 PCM amplitude units, with a minimum of 5.

The filter modifies the borrowed buffer in place, rounds the output, and clamps it to the PCM16 range. Sample count and order are preserved. Filter history persists across slices. The desktop constructs a fresh filter for each session, and the instructor calls `reset()` on `Begin`.

Noise within the speech band and unrelated speech can still reach the classifier. Offline WAV classification and replay use unfiltered audio.

## 5. Voice recognition and command handling

### 5.1 Edge Impulse model and inference adapter

The generated Edge Impulse export contains the trained command model, its metadata, signal-processing code and the LiteRT/TensorFlow Lite Micro inference runtime. The application does not train the model at runtime. The adapter reads the export's metadata rather than hardcoding label order, and passes signed PCM amplitudes to the SDK as floats using a bounded `signal_t::get_data` callback (no division by 32,768).

The classifier produces scores for four labels, `go`, `left`, `right`, and `stop`. Model confidence applies to an individual prediction. Recognition accuracy requires comparison against labeled trials. The generated [model metadata](EdgeImpulse-AI-Model/model-parameters/model_metadata.h) and [model configuration](EdgeImpulse-AI-Model/model-parameters/model_variables.h) describe the deployed impulse.

| Interface | Behavior |
|---|---|
| `classifyWindow()` | Calls `run_classifier()` with exactly one full window while continuous inference is idle. |
| `beginContinuousSession()` | Initializes SDK state and the warm-up counter when no session owns the SDK. |
| `classifySlice()` | Passes one consecutive slice to `run_classifier_continuous()`. |
| `endContinuousSession()` | Deinitializes SDK state if a continuous session is active. |

Continuous inference adds each new slice to the SDK's rolling feature state. The adapter returns `WarmingUp`, `Prediction`, or `Error`. This export produces all-zero scores during warm-up and at least one positive score on a usable prediction. Missing labels, invalid scores, unexpected warm-up results, and SDK failures end the continuous session. Invalid slice input leaves the warm-up counter unchanged. One session owns the shared SDK state at a time.

### 5.2 Rolling window

```text
Audio slices:      A       B       C       D       E       F
Time (ms):       0–250  250–500 500–750 750–1000 1000–1250 1250–1500

Slice 1:          A                          Warm-up
Slice 2:          A       B                  Warm-up
Slice 3:          A       B       C          Warm-up
Slice 4:          A       B       C       D  First usable prediction
Slice 5:                  B       C       D       E  Next prediction
Slice 6:                          C       D       E       F  Next prediction
```

This diagram represents the logical window, not a separate raw PCM array maintained by the application. Once initialized, a prediction can be produced every 250 ms. The first prediction needs approximately one second of captured audio plus processing time. A new listening session clears the inference history, so audio from an earlier session cannot fill the new window.

### 5.3 Command selection and policy (`commands.*`)

`classifyCommand()` chooses the greatest positive confidence, preserving the first model-order label on a tie. `validateCommand()` requires a known label and a finite score from **0.90 through 1.0** inclusive. It does not fall back to a lower-ranked command if the top one is invalid.

| Accepted label | Application command | Serial byte | Wireless code | Intended wrist action |
|---|---|---|---:|---|
| `left` | `LEFT` | `'1'` | 1 | Left motor: two strong buzzes |
| `right` | `RIGHT` | `'2'` | 2 | Right motor: two strong buzzes |
| `stop` | `STOP` | `'3'` | 3 | Both motors: long, strong alert |
| `go` | `GO` | `'4'` | 4 | Both motors: short, soft buzz (`START` in wrist logs) |

Duplicate suppression and cooldown limit repeated actuation.

- **Duplicate suppression.** `isNewCommand()` updates the previous-command state on every ready prediction, including rejection (`INVALID`). Consecutive identical commands are suppressed. A candidate blocked by cooldown still becomes the previous command, so the label must change or be rejected before it can become eligible again. Duplicate state resets each session.
- **Cooldown.** Movement and start commands are blocked for 1,500 ms after a successful local dispatch. A fresh STOP bypasses the cooldown and starts a new one on success. Cooldown history persists across sessions on the desktop link and embedded instructor. Suppressed commands are discarded.

Spoken STOP requests the wrist alert. The terminal controls govern the listening session.

## 6. Sessions and communication

### 6.1 Keyboard and session lifecycle

The program waits in Ready with the microphone inactive. An accepted Space tap starts a session of at most 30 seconds. A second tap stops it. Q or Ctrl+C requests application exit. `Keyboard` uses Windows console events or noncanonical POSIX terminal input and polling. Interrupt handlers set an atomic flag so the owning thread handles cleanup. On POSIX, shutdown restores terminal settings and signal handlers. Escape-sequence handling prevents function-key sequences from being interpreted as Q.

Space uses a repeat-suppression interval of 1,125 ms on Windows and 600 ms on POSIX. Rapid taps within that interval can be ignored. The app polls queued input with Space suppressed when returning to Ready. The desktop loop completes any in-progress SDK call, then rechecks session state and capture health before using the result and again before dispatch.

### 6.2 USB serial transport (`haptic_link.*`)

`HapticLink` uses COM settings and `CreateFile`/`ReadFile`/`WriteFile` on Windows. The POSIX implementation uses file descriptors, `termios`, `read()`, and `write()`. It sets 115200 baud and disables flow control where supported. The serial configuration uses 8 data bits, no parity, and one stop bit. Embedded streaming uses immediate reads and a 20 ms write timeout on Windows, and nonblocking I/O on POSIX. Opening a port waits two seconds for boards that reset on connection. Port setup errors include OS diagnostics.

The instructor uses its **native USB Serial/JTAG CDC connector**. A conventional 115200-baud 8N1 UART carries about 11,520 bytes/s, below the 32,000 bytes/s PCM stream before framing. Native USB carries the audio independently of the nominal baud setting. The wrist uses USB-to-UART for monitoring and bench input, and ESP-NOW for instructor commands.

The original `send()` function writes one ASCII command byte and maintains desktop cooldown. In embedded mode, `audio_stream.cpp` exchanges binary data with `readBytes()` and `writeBytes()`. It handles partial writes in chunks up to 512 bytes and feeds reads of up to 32 bytes into the frame parser.

### 6.3 USB frame format (`usb_protocol.h`)

Serial reads can contain partial or multiple messages. The shared protocol defines frame boundaries, payload lengths, integrity checks, and identifiers.

| Field | Bytes | Purpose |
|---|---:|---|
| Message type | 1 | Identifies operation and expected payload size |
| Session ID | 4 | Distinguishes current and previous listening sessions |
| Slice sequence | 2 | Identifies a slice and matching replies/permits |
| Payload | 0, 1 or 8,000 | Control/status, command byte, or PCM audio |
| CRC-16 | 2 | Detects accidental corruption (polynomial `0x1021`, initial `0xFFFF`) |

The seven-byte header, payload, and CRC sit between `0xC0` delimiters. Within a frame, `0xC0` becomes `0xDB 0xDC` and `0xDB` becomes `0xDB 0xDD`. Multibyte fields and PCM samples use little-endian order. `Reader<MaxPayload>` checks type, length, and CRC, then reports `Pending`, `Ready`, or `Invalid`. A delimiter resynchronizes the reader after an interrupted frame, allowing a subsequent cancellation frame to be recognized. The CRC detects accidental corruption.

The unescaped audio message uses 8,009 bytes for its header, payload, and CRC. Worst-case encoding, including both delimiters, requires 16,020 bytes. The instructor configures a 16,040-byte USB RX queue for one maximum encoded audio message and one control frame. It uses an 8,009-byte parser buffer and an 8,000-byte PCM working array. The desktop uses a 16,020-byte transmit buffer and separate 8,000-byte sample and serialized PCM arrays. Its reply parser handles payloads up to one byte. These capacities describe individual buffers. Total RAM also includes the SDK, application state, and firmware runtime.

### 6.4 Embedded session and authorization

```mermaid
sequenceDiagram
    participant PC as Computer
    participant ESP as Instructor ESP32
    participant W as Wrist ESP32
    PC->>ESP: Hello (safe handshake)
    ESP-->>PC: Hello
    PC->>ESP: Begin (new session ID)
    ESP-->>PC: Ready
    loop While the session is active
        PC->>ESP: Slice (session ID, sequence, PCM)
        ESP->>ESP: Filter, classify and apply command policy
        alt Warm-up or suppressed prediction
            ESP-->>PC: Warmup / Rejected / Duplicate / Cooldown
        else Eligible candidate
            ESP-->>PC: Candidate (command)
            PC->>PC: Check keyboard, capture health, queue and time
            alt Active and enough time remains
                PC->>ESP: Permit (matching ID and sequence)
                ESP->>ESP: Recheck session and deadlines
                ESP->>W: Submit command to ESP-NOW
                opt Broadcast repeat still authorized
                    ESP->>W: Submit the same packet after 15 ms
                end
                alt Either attempt accepted locally
                    ESP-->>PC: Dispatched (command)
                    PC->>PC: Start spoken feedback if still active
                else No attempt accepted
                    ESP-->>PC: Error
                end
            else Cancellation or insufficient time
                PC->>PC: Exit the session loop
            end
        end
    end
    PC->>ESP: End (best effort)
    opt End matches an active instructor session
        ESP-->>PC: Ready
    end
```

The sequence shows a typical session and the dispatch decision. Transport errors and expiry can also terminate the exchange.

- **Hello.** The computer expects the embedded instructor to echo Hello within 500 ms. All bytes in the encoded request are outside the bridge's ASCII command range `'1'`–`'4'`. Audio transfer starts only after the handshake and `Ready` response.
- **Begin/Ready.** Establishes a nonzero session ID, initializes model and filter state, resets duplicate tracking, and starts the instructor session timer. The desktop allows 250 ms for the Begin exchange.
- **Slice.** Carries the next slice sequence and 4,000 PCM16 samples. The instructor ignores mismatched session IDs and ends the active session on malformed framing or an invalid transition for that session. The desktop matches replies by session ID and sequence.
- **Candidate/Permit.** The instructor holds one eligible command pending. The desktop issues a permit only while capture is healthy, the queue is within its limit, and the session is active. It withholds authorization during the final 40 ms before the earlier of its slice and session deadlines. The instructor checks its own deadlines before sending. Recognition alone cannot submit a radio packet.
- **Dispatched.** At least one ESP-NOW send attempt was accepted locally. The computer checks the returned command and starts speech only while its session is active.
- **End/Error.** The desktop attempts to send End within a 25 ms budget before stopping capture. Disconnect, malformed input, invalid state, and expiry clear pending instructor work. If the first radio attempt was accepted, the instructor can report that dispatch over an available USB connection even when it suppresses the repeat. An already submitted packet cannot be recalled.

The host measures its 250 ms slice budget from retrieval of a complete slice. The instructor uses a separate clock for the 30-second session, two-second inactivity limit, and 250 ms budget from acceptance of a complete slice through command authorization and dispatch. It drains pending USB input before radio attempts. A transport failure can require an application restart. Withholding authorization near expiry ends the session and returns the desktop to Ready.

## 7. Wireless communication, haptics and feedback

### 7.1 Instructor ESP-NOW sender (`instructor.cpp`)

Both ESP32 boards use ESP-NOW in Wi-Fi station mode on channel 1 and communicate directly. The instructor configures a broadcast peer with the all-ones MAC address by default. Source configuration also permits a unicast MAC. Encryption is disabled.

The wireless packet is a packed three-byte structure.

| Byte | Contents |
|---|---|
| 0 | Magic identifier `0xA5` |
| 1 | Numeric command code (1–4, converted from ASCII) |
| 2 | 8-bit wireless sequence number |

The sequence counter starts at a random 8-bit value and increments once per logical command. The broadcast repeat reuses the same sequence for wrist deduplication. The original bridge waits 15 ms between attempts and reports the first result. In embedded mode, `audio_processing.cpp` schedules the repeat at least 15 ms after the first attempt while continuing to service USB. Observable cancellation, disconnect, or expiry can suppress a pending repeat. The first accepted attempt starts cooldown, and either accepted attempt yields one logical dispatch. Broadcasts are unacknowledged at the application level.

### 7.2 Wrist receiver and haptic drivers (`wrist.cpp`)

```mermaid
flowchart TD
    A["ESP-NOW receive callback"] --> B{"Valid size and magic?"}
    B -->|No| X["Discard"]
    B -->|Yes| C{"Same sequence as last?"}
    C -->|Yes| X
    C -->|No| D["Store pending command"]
    D --> E["Main loop reads and clears slot"]
    E --> F["handleCommand"]
    F --> G["Left DRV2605L on Wire"]
    F --> H["Right DRV2605L on Wire1"]
    G --> I["Left motor"]
    H --> J["Right motor"]
```

The receive callback checks packet size and magic, rejects the most recently seen sequence, and stores the numeric command in `pendingCmd`. The Arduino main loop reads and clears the slot and calls `handleCommand()`. This separates wireless reception from I2C driver operations. The callback has compatibility signatures for Arduino ESP32 versions before and after major version 3.

There are two DRV2605L driver objects on separate I2C buses: `Wire` uses SDA 8/SCL 9 for the left motor, and `Wire1` uses SDA 17/SCL 18 for the right. `initDriver()` selects effect library 1, ERM motor operation and internal-trigger mode. An ERM (eccentric rotating mass) motor produces vibration by rotating an off-center weight. Initialization failure is logged independently for each driver and disables output on that side. The ESP32 can still receive and log a command if a driver is absent.

| Command | Driver output programmed by `handleCommand()` |
|---|---|
| LEFT | Left only: effect 14, 100 ms wait, effect 14 |
| RIGHT | Right only: effect 14, 100 ms wait, effect 14 |
| STOP | Both: effect 16 (long, strong alert) |
| GO / START | Both: effect 49 (soft, short buzz) |

`play()` programs the driver's waveform slots, appends a terminating zero and calls `go()` to trigger the stored waveform. The wrist serial monitor also accepts keys `1`–`4` for direct motor testing and `t` to run all four patterns with 1.8-second pauses. The self-test's PASS means both drivers initialized, not that a sensor verified vibration or that the wireless path works.

The wrist uses a single `volatile` pending-command slot. A command can be overwritten or lost around the read-and-clear operation, and the blocking self-test can delay handling of received commands. Deduplication compares only the most recently seen sequence. Source authentication and confirmed delivery remain unimplemented.

### 7.3 Spoken instructor feedback (`speaker_feedback.*`)

`SpeakerFeedback::speakCommand()` maps a valid command to “left,” “right,” “stop,” or “go.” A detached thread invokes PowerShell/System.Speech on Windows, `say` on macOS, or `espeak-ng` or `spd-say` on Linux. This keeps speech playback off the inference loop.

Feedback starts after a successful local desktop dispatch, including dry run, or an embedded `Dispatched` reply while the session is active. Speech reports the local result. Playback completion is untracked, and a phrase already launched can continue after cancellation. Acoustic feedback into the microphone can affect recognition. Headphones can isolate the output.

## 8. Technology stack and embedded integration

| Technology | Role in AST |
|---|---|
| C++17 | Shared application modules and embedded inference integration |
| GNU Make 4.x | Builds the desktop executable, replay tool and tests |
| Miniaudio | Cross-platform capture, PCM ring buffer and WAV decoding |
| Edge Impulse | Model export, metadata, feature extraction and inference API |
| LiteRT / TensorFlow Lite Micro | Runs the exported neural network |
| ESP32-S3, Arduino framework, PlatformIO | Firmware execution and build/upload tooling |
| ESP-NN | Optimized neural-network kernels for Espressif targets |
| ESP-DSP | Optimized signal-processing/FFT operations for the SDK |
| Native USB CDC and OS serial APIs | Computer/instructor audio and command transport |
| ESP-NOW | Wireless instructor-to-wrist command packets |
| Adafruit DRV2605 library, Wire / Wire1 | I2C haptic driver configuration and waveform triggering |
| OS text-to-speech | Audible instructor feedback |
| Doctest | Lightweight C++ automated test framework |

The [makefile](makefile) compiles desktop and SDK sources, tracks dependencies, and applies platform-specific linking and executable naming. The model-specific `build/obj/ei-deploy-6` directory separates artifacts from previous exports. The `clean` target removes known build products and preserves recordings. `test_audio_inference` remains an alias for `test_voice_recognition`.

The instructor's [PlatformIO configuration](instructor/platformio.ini) defines the original `esp32-s3` bridge (compiles only `instructor.cpp`) and `esp32-s3-embedded` (pins espressif32 6.12.0, enables C++17, native USB CDC and the embedded inference macro). The embedded target uses a 16 MB flash partition layout, QIO/OPI memory configuration and PSRAM support. [esp32_build_sources.py](tools/esp32_build_sources.py) builds `audio_filter.cpp`, `voice_recognition.cpp` and `commands.cpp` directly from `src/` along with the exported model, Espressif SDK port and optimized kernels. The wrist's separate PlatformIO project adds the Adafruit DRV2605 library.

### Embedded inference and acceleration

Moving recognition to the instructor establishes the compute path for standalone operation. In a local development benchmark, the unaccelerated build exceeded the 250 ms slice interval. The accelerated build enabled ESP-NN neural-network kernels and ESP-DSP FFT routines through build flags and SDK source selection. Both builds used the same model export and PCM filter.

Reported ESP32-S3 benchmark results for the prerecorded GO fixture are shown below.

| Measurement | Reference ESP32 | Accelerated ESP32 |
|---|---:|---:|
| Full-window processing (unfiltered) | About 417 ms | About 51 ms |
| Continuous processing after warm-up (including filter) | 288–299 ms | 97–103 ms |

The reported scores matched between variants, and accelerated ready slices fit within the 250 ms interval in this benchmark. The benchmark measured on-board processing and separated filter, SDK DSP, inference, and remaining processing time. Integrated desktop timings also include USB exchange and any local dispatch handling.

## 9. Testing and verification

### Automated tests

The Makefile's `test` target runs five Doctest executables that cover component behavior and selected integration paths.

| Test source / target | Cases | What it establishes |
|---|---:|---|
| [test_voice_recognition.cpp](tests/test_voice_recognition.cpp) / `test_voice_recognition` | 6 | Model window/slice metadata, bounded PCM callback, invalid inputs, exclusive session ownership, warm-up/reset, SDK failures and invalid scores. |
| [test_microphone_stream.cpp](tests/test_microphone_stream.cpp) / `test_microphone_stream` | 10 | Simulated callback/device faults, queue boundaries/wrap/restart, concurrent sample order, WAV validation, duplicate rearming, listening timeout/cancellation/feedback, CLI checks, embedded framing and continuous pipeline. |
| [test_commands.cpp](tests/test_commands.cpp) / `test_commands` | 6 | Top score, empty/unknown labels, exact 90% threshold and invalid confidence values. |
| [test_haptics.cpp](tests/test_haptics.cpp) / `test_haptics` | 4 | Byte mapping, dry run, cooldown and STOP bypass, serial connection error reporting. |
| [test_audio_filter.cpp](tests/test_audio_filter.cpp) / `test_audio_filter` | 12 | Speech-band gain, rumble/DC/hiss attenuation, noise gate recovery, chunk continuity, reset, buffer boundaries and silence. |
| **Total** | **38** | Reported Windows run: **5,609 passing assertions**. |

The microphone suite replaces device and speaker operations with stubs and injects keyboard, time, and dispatch into the desktop session loop. Its concurrency test delivers 200 slices through varying callback sizes and checks their exact order. The protocol test covers reserved-byte escaping, CRC corruption, interrupted-frame recovery, and bridge-safe Hello encoding. The inference suite exercises the SDK and model with both real inference and simulated error results. The optional `test_microphone_stream --live` mode uses a physical microphone. Separate development checks exercised embedded dispatch with mocks. The repository suites do not exercise physical USB, radio transmission, motor output, or audible speech.

### Verification status

| Area | Evidence / limitation |
|---|---|
| Desktop builds and tests | The Windows application and replay utility built. The recorded Windows run passed all five suites. |
| Firmware builds | Both instructor targets built. The embedded instructor ran on physical hardware. |
| Live USB and inference | Reported Windows bench results include hundreds of USB audio slices, local dispatch of all four command codes, and two normal 30-second sessions. |
| Timing | The recorded three-session retest reports a maximum of 178 ms over 356 completed transactions. Application timings start at slice retrieval and end at the instructor reply. An earlier transfer timed out for an undetermined reason. One session ended near expiry when authorization was withheld. |
| Recognition quality | False positives and missed commands remain possible. Representative recognition accuracy and command-to-actuation latency remain unmeasured. |
| Wireless and physical feedback | Wrist reception, motor patterns, and audible playback in the integrated setup remain to be verified. |
| Cross-platform | The desktop has Windows and POSIX code paths. macOS and Linux builds and runtime behavior remain unverified for this revision. |

The physical results above reflect prior bench runs. The source establishes the implemented behavior and the scope of the automated suites.

## 10. Limitations and future development

Validation is limited to the component tests and bench runs described above. On-slope operation and suitability for safety-critical communication remain unverified. Further evaluation includes USB timeout diagnosis, representative noise and speech trials, and measurement of end-to-end command-to-actuation latency. The wrist handoff, delivery acknowledgement, wireless security, and hardware accessibility and failure behavior remain areas for development.

Standalone operation would require direct microphone capture on the instructor ESP32, local controls and feedback, portable power, and validated haptic hardware. The standalone authorization path would need to preserve cancellation and command-age protections currently split across the computer and instructor. The USB path can continue to serve as a regression and integration interface.
