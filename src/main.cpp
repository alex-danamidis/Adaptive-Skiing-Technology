#include <algorithm>
#include <cstdint>
#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <chrono>
#include <thread>
#include <string_view>
#include <system_error>
#include <utility>

#include "audio_filter.h"
#include "voice_recognition.h"
#include "audio_stream.h"
#include "usb_protocol.h"
#include "speaker_feedback.h"
#include "commands.h"
#include "haptic_link.h" 
#include "keyboard_input.h"
#include "microphone.h"
 

using namespace std;
namespace fs = std::filesystem;
// The loader expects a little-endian 44-byte header with data immediately after fmt.
#pragma pack(push, 1)
struct WavHeader{
    char riff[4];
    uint32_t overall_size;
    char wave[4];
    char fmt_chunk[4];
    uint32_t length_fmt;
    uint16_t format_type;
    uint16_t channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
    char data_chunk[4];
    uint32_t data_size;
};
#pragma pack(pop)
static_assert(sizeof(WavHeader) == 44);

bool read_wav_file(const string& path, vector<int16_t>& pcm){
    ifstream wav(path, ifstream::binary);
    if(!wav.is_open()){
        cerr << "Error: Could not open file: " << path << endl;
        return false;
    }

    WavHeader header;
    wav.read(reinterpret_cast<char*>(&header), sizeof(WavHeader));
    if(!wav){
        cerr << "Error: File too short to contain a valid WAV header.\n";
        return false;
    }

    if(memcmp(header.riff, "RIFF", 4) != 0 || memcmp(header.wave, "WAVE", 4) != 0 ||
       memcmp(header.fmt_chunk, "fmt ", 4) != 0 || header.length_fmt != 16 ||
       memcmp(header.data_chunk, "data", 4) != 0){
        cerr << "Error: Expected a canonical WAV header with fmt followed by data.\n";
        return false;
    }

    if(header.format_type != 1 || header.channels != 1 || header.bits_per_sample != 16){
        cerr << "Error: Only 16-bit mono PCM WAV files are supported.\n";
        return false;
    }

    const auto& model = audioModelInfo();
    if(header.sample_rate != model.sampleRate){
        cerr << "Error: Expected sample rate " << model.sampleRate << " Hz, but file is " << header.sample_rate << " Hz.\n";
        return false;
    }
    if(header.block_align != sizeof(int16_t) || header.byte_rate != model.sampleRate * sizeof(int16_t)){
        cerr << "Error: WAV block alignment or byte rate is invalid.\n";
        return false;
    }

    if(header.data_size == 0){
        cerr << "Error: WAV has an empty PCM payload.\n";
        return false;
    }
    if(header.data_size % sizeof(int16_t) != 0){
        cerr << "Error: WAV has an odd-byte PCM payload.\n";
        return false;
    }
    const auto expectedSize = static_cast<streamoff>(sizeof(WavHeader)) + header.data_size;
    if(static_cast<streamoff>(header.overall_size) + 8 != expectedSize){
        cerr << "Error: WAV RIFF size does not match the declared PCM payload.\n";
        return false;
    }
    wav.seekg(0, ios::end);
    const auto fileSize = wav.tellg();
    if(fileSize < expectedSize){
        cerr << "Error: WAV payload is truncated.\n";
        return false;
    }
    if(fileSize != expectedSize){
        cerr << "Error: WAV contains data beyond the declared PCM payload.\n";
        return false;
    }
    wav.seekg(sizeof(WavHeader), ios::beg);
    const auto sampleCount = static_cast<size_t>(header.data_size / sizeof(int16_t));
    const auto samplesToRead = min(sampleCount, model.windowSamples);
    // Read the first model window and leave zeros after short clips.
    pcm.assign(model.windowSamples, 0);
    if(!wav.read(reinterpret_cast<char*>(pcm.data()), samplesToRead * sizeof(int16_t))){
        cerr << "Error: Could not read the WAV model window.\n";
        return false;
    }

    cout << "Loaded " << sampleCount << " audio samples (" << static_cast<float>(sampleCount) / header.sample_rate << "s) from " << path << "\n";
    return true;
}

static CommandPrediction selectPrediction(const AudioInferenceResult& result, vector<CommandPrediction>& scores) {
    const auto& labels = audioModelInfo().labels;
    scores.resize(labels.size());
    for (size_t i = 0; i < labels.size(); ++i) {
        scores[i].label = labels[i];
        scores[i].confidence = result.scores[i];
    }
    return classifyCommand(scores);
}

bool classify_file(const string& file_path, HapticLink& link, bool detailed){
    vector<int16_t> audio_buffer;
    if(!read_wav_file(file_path, audio_buffer)){
        cerr << "Skipping file: " << file_path << "\n";
        return false;
    }

    const auto result = classifyWindow(audio_buffer.data(), audio_buffer.size());
    if(result.status != AudioInferenceStatus::Prediction){
        cerr << "Error: WAV inference failed (adapter error " << static_cast<int>(result.error)
             << ", SDK status " << result.sdkError << ").\n";
        return false;
    }

    vector<CommandPrediction> scores;
    const auto prediction = selectPrediction(result, scores);
    Command command = validateCommand(prediction);

    if (detailed) {
        cout << "\nClassification Results: " << file_path << "\n";
        const auto millis = [](int64_t micros) { return (micros + 500) / 1000; };
        cout << "Timing: DSP " << millis(result.dspMicros) << "ms, inference "
             << millis(result.inferenceMicros) << " ms\n\n";

        for (const auto& score : scores) {
            cout << " " << left << setw(12) << score.label << ": " << fixed << setprecision(3) << score.confidence << "\n";
        }
        cout << "\nPredicted Command: [" << prediction.label << "] (confidence: " << fixed << setprecision(1)
             << (prediction.confidence * 100.0f) << "%)\n";
    } else {
        cout << left << setw(35) << fs::path(file_path).filename().string() << " -> [" << setw(8)
             << prediction.label << "] " << fixed << setprecision(1) << (prediction.confidence * 100.0f) << "%\n";
    }

    if (command == Command::INVALID) {
        cout << "Command rejected.\n";
        return true;
    }
    cout << "Command accepted.\n";
    return link.send(command) != HapticLink::SendResult::Failed;
}

namespace {
using namespace std::chrono_literals;
constexpr auto kListeningLimit = 30s;

Command liveCommandEvent(const CommandPrediction& prediction, Command& previous, bool verbose) {
    const auto command = validateCommand(prediction);
    const bool fresh = isNewCommand(command, previous);
    if (verbose) {
        cout << prediction.label << " " << fixed << setprecision(1)
             << prediction.confidence * 100.0f << "% - ";
    }
    if (command == Command::INVALID) {
        if (verbose) cout << "Rejected\n" << flush;
        return Command::INVALID;
    }
    if (!fresh) {
        if (verbose) cout << "Duplicate\n" << flush;
        return Command::INVALID;
    }
    if (verbose) cout << "Accepted\n" << flush;
    return command;
}

// Inject input, time, and dispatch for session tests.
template<class ReadKey, class Now, class Send>
pair<Key, bool> listenSession(MicrophoneCapture& capture, vector<int16_t>& samples,
                              bool verbose, const SpeakerFeedback& speaker,
                              ReadKey readKey, Now now, Send send) {
    AudioFilter filter;
    string error;
    if (!beginContinuousSession()) {
        cerr << "Could not initialize continuous inference.\n";
        return {Key::None, false};
    }
    if (!capture.start(error)) {
        endContinuousSession();
        cerr << error << '\n';
        return {Key::None, false};
    }

    // Give the session its full listening time after the device starts.
    const auto started = now();
    auto lastDelivery = started;
    vector<CommandPrediction> scores;
    auto previous = Command::INVALID;
    Key key = readKey(false); // Ignore Space queued during startup, while still observing Q.
    bool expired = false;
    bool serialFailed = false;
    const auto pollActive = [&] {
        key = readKey(true);
        expired = now() - started >= kListeningLimit;
        return key == Key::None && !expired;
    };
    const auto captureHealthy = [&] {
        const auto health = capture.health();
        if (health != CaptureReadStatus::Ready) {
            error = captureReadError(health);
            return false;
        }
        return true;
    };
    if (key == Key::None) {
        cout << "Listening (limit " << kListeningLimit.count() << " s). Space stops. Q exits.\n" << flush;
    }

    while (key == Key::None && pollActive()) {
        const auto read = capture.tryReadSlice(samples.data(), samples.size());
        if (read == CaptureReadStatus::Pending) {
            if (now() - lastDelivery >= 2s) {
                error = "No complete microphone slice arrived for two seconds.";
                break;
            }
            this_thread::sleep_for(2ms);
            continue;
        }
        if (read != CaptureReadStatus::Ready) {
            error = captureReadError(read);
            break;
        }
        lastDelivery = now();
        if (!pollActive()) {
            break;
        }

        filter.process(samples.data(), samples.size());
        const auto result = classifySlice(samples.data(), samples.size());
        // Input, time, and capture health may have changed during the blocking SDK call.
        if (!pollActive() || !captureHealthy()) {
            break;
        }
        if (result.status == AudioInferenceStatus::Error) {
            error = "Continuous inference failed (adapter error " + to_string(static_cast<int>(result.error)) +
                    ", SDK status " + to_string(result.sdkError) + ").";
            break;
        }
        if (result.status == AudioInferenceStatus::Prediction) {
            const auto command = liveCommandEvent(selectPrediction(result, scores), previous, verbose);
            if (command != Command::INVALID) {
                // Verbose output can block. Recheck session state before dispatch.
                if (!pollActive() || !captureHealthy()) {
                    break;
                }
                const auto sendResult = send(command);
                if (sendResult == HapticLink::SendResult::Failed) {
                    error = "Serial dispatch failed.";
                    serialFailed = true;
                    break;
                }
                if (sendResult == HapticLink::SendResult::Success) {
                    speaker.speakCommand(command);
                }
                cout << flush;
            }
        }
    }

    string stopError;
    const bool stopped = capture.stop(stopError);
    endContinuousSession();
    if (!error.empty() || !stopped) {
        cerr << "Listening stopped. " << (error.empty() ? stopError : error) << '\n';
    } else if (key == Key::None && expired) {
        cout << "Listening limit reached.\n";
    } else if (key == Key::Space) {
        cout << "Listening stopped.\n";
    }
    return {key, serialFailed};
}

int runListening(bool verbose, const string& port, bool embeddedInference) {
    const auto& model = audioModelInfo();
    if (model.sampleRate != kMicrophoneSampleRate) {
        cerr << "The microphone and model sample rates differ.\n";
        return 1;
    }
    if (embeddedInference && model.sliceSamples != embedded::kSliceSamples) {
        cerr << "The model and instructor slice sizes differ.\n";
        return 1;
    }

    Keyboard keyboard;
    if (!keyboard.open()) {
        cerr << "Live listening requires a usable console or terminal.\n";
        return 1;
    }

    HapticLink link; // Keep the port and cooldown across sessions.
    if (!port.empty() && !link.open(port, true, embeddedInference)) {
        return 1;
    }
    SpeakerFeedback speaker;

    MicrophoneCapture capture(model.sliceSamples);
    vector<int16_t> samples(model.sliceSamples);
    auto key = keyboard.read(false);
    while (key != Key::Quit && key != Key::Error) {
        cout << "Ready. Space starts listening. Q exits.\n" << flush;
        while ((key = keyboard.read()) == Key::None) {
            this_thread::sleep_for(5ms);
        }
        if (key == Key::Space) {
            const auto [sessionKey, serialFailed] = embeddedInference
                ? listenEmbeddedSession(keyboard, capture, link, speaker, verbose)
                : listenSession(
                capture, samples, verbose, speaker,
                [&](bool allowSpace) { return keyboard.read(allowSpace); },
                [] { return chrono::steady_clock::now(); },
                [&](Command command) { return link.send(command, verbose); });
            if (serialFailed) return 1;
            key = sessionKey;
            if (key != Key::Quit && key != Key::Error) {
                key = keyboard.discardQueuedSpace();
            }
        }
    }
    if (key == Key::Error) {
        cerr << "Could not read keyboard input.\n";
        return 1;
    }
    cout << "Exiting.\n";
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    string target_path;
    string port;
    bool directoryRequested = false;
    bool listen = false;
    bool verbose = false;
    bool embeddedInference = false;

    const auto hasPathValue = [&](int index) {
        return index < argc && argv[index][0] != '\0' && argv[index][0] != '-';
    };
    for(int i = 1; i < argc; i++){
        const string_view arg = argv[i];
        const bool fileOption = arg == "-f" || arg == "--file";
        const bool directoryOption = arg == "-d" || arg == "--dir";
        const bool positionalPath = !arg.empty() && arg.front() != '-';
        if(fileOption || directoryOption || positionalPath){
            if(!positionalPath && !hasPathValue(i + 1)){
                cerr << "Error: " << arg << " requires a " << (directoryOption ? "directory" : "file") << " path.\n";
                return 1;
            }
            if(!target_path.empty()){
                cerr << "Error: Specify only one WAV input path.\n";
                return 1;
            }
            target_path = positionalPath ? argv[i] : argv[++i];
            directoryRequested = directoryOption;
        }else if(arg == "-p" || arg == "--port"){
            if(!hasPathValue(i + 1)){
                cerr << "Error: " << arg << " requires a serial port (e.g. /dev/ttyACM0 or COM5).\n";
                return 1;
            }
            if(!port.empty()){
                cerr << "Error: Specify only one serial port.\n";
                return 1;
            }
            port = argv[++i];
        }else if(arg == "--listen"){
            listen = true;
        }else if(arg == "--embedded"){
            embeddedInference = true;
        }else if(arg == "--verbose"){
            verbose = true;
        }else if(arg.empty()){
            cerr << "Error: Empty argument.\n";
            return 1;
        }else{
            cerr << "Error: Unknown argument '" << arg << "'.\n";
            return 1;
        }
    }

    if(embeddedInference && (!listen || port.empty())){
        cerr << "Error: --embedded requires --listen and --port.\n";
        return 1;
    }
    if(listen){
        if(!target_path.empty()){
            cerr << "Error: WAV paths are file-mode arguments.\n";
            return 1;
        }
        return runListening(verbose, port, embeddedInference);
    }
    if(verbose){
        cerr << "Error: --verbose requires --listen.\n";
        return 1;
    }

    if(target_path.empty()){
        cerr << "Usage:\n"; 
        cerr << " Single file: " << argv[0] << " -f <path_to_wav_file> [-p PORT]\n";
        cerr << " Directory: " << argv[0] << " -d <path_to_directory> [-p PORT]\n";
        cerr << " Live listening: " << argv[0] << " --listen [--verbose] [-p PORT]\n";
        cerr << " Embedded listening: " << argv[0] << " --listen --embedded -p PORT [--verbose]\n";
        cerr << "   --verbose shows predictions, command decisions, and cooldown diagnostics.\n";
        cerr << "Example:\n"; 
        cerr << " " << argv[0] << " -f testWavs/goSampleTrained.wav\n";
        return 1;
    }

    std::error_code pathError;
    const auto targetStatus = fs::status(target_path, pathError);
    if(pathError || !(directoryRequested ? fs::is_directory(targetStatus) : fs::is_regular_file(targetStatus))){
        cerr << "Error: Could not use " << target_path << " as a WAV "
             << (directoryRequested ? "directory" : "file") << ".";
        if(pathError) cerr << " " << pathError.message();
        cerr << '\n';
        return 1;
    }
    HapticLink link;
    if(!port.empty() && !link.open(port)){
        return 1;
    }
    if (!directoryRequested) {
        return classify_file(target_path, link, true) ? 0 : 1;
    }

    cout << "\nProcessing Directory: " << target_path << "\n";
    // Directory testing treats each WAV independently and paces hardware sends between files.
    link.setCooldownMs(0);
    size_t processed = 0;
    size_t failed = 0;
    for (fs::directory_iterator entry(target_path, pathError), end; !pathError && entry != end;
         entry.increment(pathError)) {
        if (entry->path().extension() != ".wav") continue;
        std::error_code entryError;
        const bool regularFile = entry->is_regular_file(entryError);
        if (entryError) {
            cerr << "Error: Could not inspect " << entry->path() << ": " << entryError.message() << '\n';
            ++failed;
        } else if (regularFile) {
            if (classify_file(entry->path().string(), link, false)) ++processed;
            else ++failed;
            if (link.isOpen()) this_thread::sleep_for(chrono::seconds(2));
        }
    }
    if (pathError) cerr << "Error: Could not enumerate " << target_path << ": " << pathError.message() << '\n';
    cout << "\nCompleted processing " << processed << " files.\n";
    if (failed != 0) cerr << "Failed to process " << failed << " WAV file(s).\n";
    return pathError || failed != 0 ? 1 : 0;
}
