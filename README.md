# Adaptive-Skiing-Technology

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

