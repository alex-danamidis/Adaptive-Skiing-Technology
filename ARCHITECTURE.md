# AST Architecture

## System overview

- **Computer** captures microphone audio, runs the interactive session, and provides spoken feedback. It also runs recognition in desktop mode.
- **Instructor ESP32-S3** runs either a serial-to-radio bridge or the embedded recognition pipeline. Both builds send eligible commands to the wrist over ESP-NOW.
- **Wrist ESP32-S3** implements wireless command reception and I²C control for two DRV2605L motor drivers.

The laptop-assisted MVP exercises the recognition and haptic paths while the laptop supplies capture, controls, and feedback. Standalone operation would move those functions to the instructor unit.

## Processing pipelines

### Desktop mode

```mermaid
flowchart LR
    Mic["Computer microphone"] --> Queue["PCM ring buffer"]
    Queue --> Process["Computer filters, classifies, and validates"]
    Process --> Send["Desktop dispatch and cooldown"]
    Send -->|USB command byte| Bridge["Instructor bridge"]
    Bridge -->|ESP-NOW| Wrist["Wrist firmware"]
    Send -->|Local success or dry run| Speech["Computer speech"]
```

Desktop mode is the development and fallback path. It can exercise live recognition and feedback without either board. The desktop checks for cancellation and expiry before reading audio, then checks session and capture health after inference.

### Embedded mode

```mermaid
flowchart LR
    Capture["Computer microphone and ring buffer"] -->|PCM slices over USB| Instructor["Instructor filters, classifies, and validates"]
    Instructor -->|Eligible command over ESP-NOW| Wrist["Wrist firmware"]
    Instructor -->|Slice result over USB| Result["Computer receives result"]
    Result -->|Dispatched while active| Speech["Computer speech"]
```

Embedded mode moves the same filter, model, and command policy onto the instructor. The board decides whether to dispatch and returns one result per slice. The computer supplies unfiltered PCM, starts and ends the session, and waits for each result before sending more audio.

### Audio and command policy

| Parameter | Value |
| --- | --- |
| Capture and USB audio | 16 kHz mono signed PCM16, little-endian on USB |
| Audio slice | 4,000 samples, 8,000 bytes, 250 ms |
| Microphone ring capacity | Two slices, 8,000 samples, 500 ms |
| Model window and warm-up | One second. The first prediction is on the fourth successful slice. |
| Command confidence | Highest score must be a known command with finite confidence from 0.90 through 1.0 |
| Cooldown | 1.5 seconds after a successful local dispatch. Fresh STOP bypasses it and starts a new cooldown. |
| Listening session | Up to 30 seconds. Two seconds without a complete slice also ends listening. |

The miniaudio callback produces samples while the application consumes complete slices. The bounded ring absorbs short scheduling delays. An overrun ends capture to avoid joining samples across a gap. The live filter uses a 200 Hz high-pass, a 4 kHz low-pass, and an adaptive noise gate to reduce rumble and steady noise. Filter state carries across slices and resets on a new session.

Continuous inference advances the rolling window by one slice per call. The SDK’s shared state has one session owner, and the successful slice count determines warm-up. The adapter validates scores once a prediction is available. Command validation then checks the highest score and its label, with no fallback to lower-ranked commands. Consecutive valid predictions of the same command count as one event, even when cooldown suppresses the first event. Rejection or a different command rearms it. Cooldown persists across listening sessions.

Speech starts asynchronously after local dispatch succeeds. Dry run uses the same desktop feedback path. WAV classification uses the separate full-window inference path and skips the live filter and duplicate policy.

## Communication and hardware

### USB and embedded sessions

Desktop mode sends a single ASCII command byte. Embedded mode uses native USB CDC because raw PCM alone needs 32,000 bytes/s, beyond the capacity of a 115200-baud UART. A frame contains a message type, a session ID, a slice sequence, an optional payload, and a CRC-16. Delimiters and byte escaping let the reader recover at the next frame after an interrupted write. The CRC detects accidental corruption, the session ID separates listening sessions, and the sequence matches a result to its slice.

```mermaid
sequenceDiagram
    participant PC as Computer
    participant I as Instructor
    participant W as Wrist
    PC->>I: Hello
    I-->>PC: Hello
    PC->>I: Begin with session ID
    I-->>PC: Ready
    loop One slice at a time
        PC->>I: Slice with ID, sequence, and PCM
        Note over I: Filter, classify, and apply command policy
        opt Command is eligible
            I->>W: Submit ESP-NOW command
        end
        I-->>PC: Result for the same slice
    end
    PC->>I: End (best effort)
```

The app requires the matching `Ready` reply before streaming. The instructor returns `Warmup`, `Rejected`, `Duplicate`, `Cooldown`, `Dispatched`, or `Error`. The app allows 250 ms from retrieving a slice to receiving its result. The instructor checks session validity and slice age after inference. An already received slice can still dispatch before the instructor processes `End`. Once `End` is processed, the instructor ignores further slices from that session.

### ESP-NOW and wrist output

Both boards use Wi-Fi channel 1. The default instructor configuration broadcasts a packet containing a magic byte, numeric command, and radio sequence. The instructor repeats the packet after 15 ms with the same sequence, so the wrist can discard the repeat. The receive callback hands the command to the main loop for I²C motor control.

The firmware implements the intended patterns below. Physical haptic output remains unverified because the required hardware was unavailable.

| Model label | Bridge byte | Radio code | Intended vibration pattern |
| --- | --- | --- | --- |
| `left` | `'1'` | 1 | Left motor, two strong buzzes with a 100 ms pause |
| `right` | `'2'` | 2 | Right motor, two strong buzzes with a 100 ms pause |
| `stop` | `'3'` | 3 | Both motors, long strong alert |
| `go` | `'4'` | 4 | Both motors, short soft buzz, logged as START |

The left DRV2605L uses `Wire` with SDA GPIO 8 and SCL GPIO 9. The right uses `Wire1` with SDA GPIO 17 and SCL GPIO 18. The wrist’s USB-to-UART console supports manual commands `1`–`4` and `t` for a motor self-test.

Desktop success means the serial write succeeded, or the dry run accepted the command. Embedded `Dispatched` means the instructor’s ESP-NOW API accepted at least one send attempt. Wrist reception and motor output are separate events. The application receives no acknowledgement from the wrist.

## Repository structure

| Location | What to find there |
| --- | --- |
| [src/](src/) | `main.cpp` selects modes. `microphone.*`, `keyboard_input.*`, and `speaker_feedback.*` handle laptop I/O. `audio_filter.*`, `voice_recognition.*`, and `commands.*` are shared processing and policy. `haptic_link.*`, `audio_stream.*`, and `usb_protocol.h` handle command and audio transport. |
| [instructor/](instructor/) | `instructor.cpp` implements the bridge and shared radio sender. `audio_processing.cpp` handles embedded sessions and slice processing. |
| [wrists/](wrists/) | ESP-NOW receiver, command-to-motor mapping, and wrist bench controls. |
| [EdgeImpulse-AI-Model/](EdgeImpulse-AI-Model/) | Generated model, audio metadata, and inference SDK. |
| [third_party/](third_party/) | Vendored miniaudio and Doctest. |
| [tools/](tools/) | WAV replay utility and PlatformIO source selection. |
| [tests/](tests/), [testWavs/](testWavs/) | Host suites and prerecorded audio fixtures. |

## Technology choices and performance

The host uses C++17, GNU Make, and miniaudio for cross-platform audio capture and buffering. The Edge Impulse export uses TensorFlow Lite Micro and supplies the feature extraction and model. The embedded instructor target uses PlatformIO `espressif32@6.12.0` with the original Arduino ESP32 2.0.17 core. ESP-DSP accelerates signal processing and ESP-NN accelerates neural-network kernels, allowing inference to keep up with the slice interval in the recorded benchmark.

The December 2026 embedded bring-up notes report these ESP32-S3 measurements for the prerecorded GO fixture, using the same model export in both builds. The timings cover board processing only.

| Measurement | Unaccelerated | Accelerated |
| --- | ---: | ---: |
| Full-window processing, unfiltered | About 417 ms | About 51 ms |
| Continuous processing after warm-up, including the filter | 288–299 ms | 97–103 ms |

The unaccelerated continuous path exceeded the 250 ms slice interval. Acceleration brought board processing below that interval in the benchmark. Measure the integrated path separately to account for USB transfer and dispatch.

## Testing

The host suites use Doctest. Capture and session tests use a simulated audio device and scripted inputs. The inference path runs the real filter and model, and the feedback test uses a deterministic command score after inference.

| Suite | Coverage |
| --- | --- |
| `test_voice_recognition` | PCM bounds, full and continuous inference, warm-up, session restart, and SDK errors |
| `test_microphone_stream` | Buffering, concurrent sample order, capture failures, desktop sessions and feedback, WAV and CLI handling, and embedded USB framing |
| `test_commands` | Prediction selection, label mapping, and confidence validation |
| `test_haptics` | Command bytes, dry-run behavior, cooldown, STOP bypass, and serial open errors |
| `test_audio_filter` | Speech-band response, noise attenuation, filter state, and buffer handling |

`test_microphone_stream --live` uses a physical microphone. Bench testing exercised embedded USB communication on Windows and with a native macOS build, including live microphone capture. Coverage of wrist reception, audible feedback, and reconnect behavior still needs confirmation. The automated suites leave physical checks and operating latency to bench testing.

## Current limitations and future development

Embedded listening can stop when a USB reply fails to reach the host within 250 ms. The timeout persisted with the original Arduino core, the experimental SOF correction, and Arduino 3.3.9. It also occurred across Windows and macOS, both ESP32-S3 boards, and different cables and USB ports. One trace captured timely inference and a full instructor write count with zero reply bytes read by the host. The exact cause remains unconfirmed. Continuous USB audio streaming is temporary pending direct microphone capture on the instructor.

Speech recognition can miss or misclassify commands. RIGHT recognition was less reliable during Windows bench testing. Representative speech and noise trials, radio range and packet-loss measurements, and command-to-vibration latency are still needed. The default broadcast is unencrypted, the wrist keeps only one pending command, and speech playback completion is untracked. A dispatch or spoken phrase already in progress can finish after cancellation.

A standalone instructor needs direct microphone capture, local session controls and feedback, portable power, and integrated hardware. The embedded build already owns recognition and dispatch. The next stage needs to validate the new capture and controls, verify feedback and communication under representative conditions, and establish how the system handles failures before operational use.
