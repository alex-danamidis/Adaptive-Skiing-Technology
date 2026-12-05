#include <charconv>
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

#include "audio_inference.h"
#include "commands.h"
#include "haptic_link.h" 
#include "host_keyboard.h"
#include "microphone.h"
#include "pcm_filter.h"
 

using namespace std;
namespace fs = std::filesystem;
HapticLink g_link; 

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

    if(strncmp(header.riff, "RIFF", 4) != 0 || strncmp(header.wave, "WAVE", 4) != 0){
        cerr << "Error: Not a valid RIFF/WAVE file.\n";
        return false;
    }

    if(header.channels != 1 || header.bits_per_sample != 16){
        cerr << "Error: Only 16-bit mono PCM WAV files are supported (found " << header.channels << " channels, " << header.bits_per_sample << " bits).\n";
        return false;
    }

    const auto modelRate = audioModelInfo().sampleRate;
    if(header.sample_rate != modelRate){
        cerr << "Warning: Expected sample rate " << modelRate << " Hz, but file is " << header.sample_rate << " Hz.\n";
    }

    if(header.data_size % sizeof(int16_t) != 0){
        cerr << "Error: WAV has an odd-byte PCM payload.\n";
        return false;
    }
    wav.seekg(0, ios::end);
    if(wav.tellg() < static_cast<streamoff>(sizeof(WavHeader)) + header.data_size){
        cerr << "Error: WAV payload is truncated.\n";
        return false;
    }
    wav.seekg(sizeof(WavHeader), ios::beg);
    pcm.resize(header.data_size / sizeof(int16_t));
    if(header.data_size != 0 && !wav.read(reinterpret_cast<char*>(pcm.data()), header.data_size)){
        cerr << "Error: Could not read the complete WAV payload.\n";
        return false;
    }

    cout << "Loaded " << pcm.size() << " audio samples (" << (float)pcm.size() / header.sample_rate << "s) from " << path << "\n";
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

void classify_file(const string& file_path, bool verbose=false){
    vector<int16_t> audio_buffer;
    if(!read_wav_file(file_path, audio_buffer)){
        cerr << "Skipping file: " << file_path << "\n";
        return;
    }

    const auto& model = audioModelInfo();
    // Match the old signal callback: keep the first window and zero-pad short input.
    audio_buffer.resize(model.windowSamples, 0);
    const auto result = classifyWindow(audio_buffer.data(), audio_buffer.size());
    if(result.status != AudioInferenceStatus::Prediction){
        cerr << "Error: WAV inference failed (adapter error " << static_cast<int>(result.error)
             << ", SDK status " << result.sdkError << ").\n";
        return;
    }

    vector<CommandPrediction> scores;
    const auto prediction = selectPrediction(result, scores);
    Command command = validateCommand(prediction);

    if(verbose){
        cout << "\nClassification Results: " << file_path << "\n";
        const auto millis = [](int64_t micros) { return (micros + 500) / 1000; };
        cout << "Timing: DSP " << millis(result.dspMicros) << "ms, inference "
             << millis(result.inferenceMicros) << " ms, anomaly " << millis(result.anomalyMicros) << " ms\n\n";

        for(const auto& score : scores){
            cout << " " << left << setw(12) << score.label << ": " << fixed << setprecision(3) << score.confidence << "\n";
        }
        cout << "\nPredicted Command: [" << prediction.label << "] (confidence: " << fixed << setprecision(1) << (prediction.confidence * 100.0f) << "%)\n";
    }
    else{
        cout << left << setw(35) << fs::path(file_path).filename().string() << " -> [" << setw(8) << prediction.label << "] " << fixed << setprecision(1) << (prediction.confidence * 100.0f) << "%\n";
    }

    // check if command was accepted
    if (command == Command::INVALID) {
        cout << "Command rejected.\n";
    } else {
        cout << "Command accepted.\n";
        g_link.send(command); // pass command to haptic module
    }
}

namespace {
using namespace std::chrono_literals;

Command liveCommandEvent(const CommandPrediction& prediction, Command& previous, bool verbose) {
    const auto command = validateCommand(prediction);
    if (verbose) {
        cout << prediction.label << " " << fixed << setprecision(1)
             << prediction.confidence * 100.0f << "% - ";
    }
    if (command == Command::INVALID) {
        if (verbose) cout << "Rejected\n" << flush;
        previous = Command::INVALID;
        return Command::INVALID;
    }
    if (command == previous) {
        if (verbose) cout << "Duplicate\n" << flush;
        return Command::INVALID;
    }
    // Remember the event even if the link drops it during cooldown.
    previous = command;
    if (verbose) cout << "Accepted\n" << flush;
    return command;
}

// The input and clock are supplied by the host loop so session boundaries can be tested without a terminal.
template<class ReadKey, class Now>
Key listenSession(MicrophoneCapture& capture, vector<int16_t>& samples, chrono::milliseconds limit,
                   HapticLink& dryRunLink, bool verbose, ReadKey readKey, Now now) {
    PcmFilter filter;
    filter.reset();
    string error;
    if (!beginContinuousSession()) {
        cerr << "Could not initialize continuous inference.\n";
        return Key::None;
    }
    if (!capture.start(error)) {
        endContinuousSession();
        cerr << error << '\n';
        return Key::None;
    }

    const auto started = now();
    auto lastDelivery = started;
    vector<CommandPrediction> scores;
    auto previous = Command::INVALID;
    Key key = readKey(false); // Ignore Space queued during startup, while still observing Q.
    bool expired = false;
    const auto pollActive = [&] {
        key = readKey(true);
        expired = chrono::duration_cast<chrono::milliseconds>(now() - started) >= limit;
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
        cout << "Listening (limit " << limit.count() << " ms). Space stops. Q exits.\n" << flush;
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
                if (!pollActive() || !captureHealthy()) {
                    break;
                }
                dryRunLink.send(command, verbose);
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
    return key;
}

int runListening(chrono::milliseconds limit, bool verbose) {
    const auto& model = audioModelInfo();
    if (model.sampleRate != kMicrophoneSampleRate) {
        cerr << "The microphone and model sample rates differ.\n";
        return 1;
    }
    Keyboard keyboard;
    if (!keyboard.open()) {
        cerr << "Live listening requires a usable console or terminal.\n";
        return 1;
    }

    MicrophoneCapture capture(model.sliceSamples);
    vector<int16_t> samples(model.sliceSamples);
    HapticLink dryRunLink; // Left unopened, with cooldown shared across listening sessions.
    auto key = keyboard.read(false);
    while (key != Key::Quit && key != Key::Error) {
        cout << "Ready. Space starts listening. Q exits.\n" << flush;
        while ((key = keyboard.read()) == Key::None) {
            this_thread::sleep_for(5ms);
        }
        if (key == Key::Space) {
            key = listenSession(capture, samples, limit, dryRunLink, verbose,
                                [&](bool allowSpace) { return keyboard.read(allowSpace); },
                                [] { return chrono::steady_clock::now(); });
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
    string target_path = "";
    string port = "";
    bool is_directory = false;
    bool listen = false;
    bool verbose = false;
    bool fileModeRequested = false;
    bool unknownOption = false;
    bool hasSessionLimit = false;
    chrono::milliseconds sessionLimit{10000};

    for(int i = 1; i < argc; i++){
        if((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--file") == 0)){
            if(i + 1 < argc){
                target_path = argv[++i];
                is_directory = false;
                fileModeRequested = true;
            }
            else{
                cerr << "Error: " << argv[i] << " requires a file path.\n";
                return 1;
            }
        }
        else if(strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--dir") == 0){
            if(i + 1 < argc){
                target_path = argv[++i];
                is_directory = true;
                fileModeRequested = true;
            }
            else{
                cerr << "Error: " << argv[i] << " requires a directory path.\n";
                return 1;
            }
        }else if(strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0){
            if(i + 1 < argc && string_view(argv[i + 1]) != "--listen"){
                port = argv[++i];
                fileModeRequested = true;
            }
            else{
                cerr << "Error: " << argv[i] << " requires a serial port (e.g. /dev/ttyACM0 or COM5).\n";
                return 1;
            }
        }else if(string_view(argv[i]) == "--listen"){
            listen = true;
        }else if(string_view(argv[i]) == "--verbose"){
            verbose = true;
        }else if(string_view(argv[i]) == "--session-ms"){
            if(i + 1 == argc || hasSessionLimit){
                cerr << "Error: Use --session-ms once with a positive integer.\n";
                return 1;
            }
            const string_view value = argv[++i];
            chrono::milliseconds::rep count{};
            const auto parsed = from_chars(value.data(), value.data() + value.size(), count);
            if(parsed.ec != errc{} || parsed.ptr != value.data() + value.size() || count <= 0){
                cerr << "Error: --session-ms requires a positive integer.\n";
                return 1;
            }
            sessionLimit = chrono::milliseconds{count};
            hasSessionLimit = true;
        }else if(argv[i][0] != '-'){
            target_path = argv[i];
            fileModeRequested = true;
        }else{
            unknownOption = true;
        }
    }

    if(listen){
        if(fileModeRequested || unknownOption){
            cerr << "Error: --listen accepts only --session-ms and --verbose. WAV paths and serial options are file-mode arguments.\n";
            return 1;
        }
        return runListening(sessionLimit, verbose);
    }
    if(hasSessionLimit){
        cerr << "Error: --session-ms requires --listen.\n";
        return 1;
    }
    if(verbose){
        cerr << "Error: --verbose requires --listen.\n";
        return 1;
    }

    if(target_path.empty()){
        cerr << "Usage:\n"; 
        cerr << " Single file: " << argv[0] << " -f <path_to_wav_file>\n";
        cerr << " Directory: " << argv[0] << " -d <path_to_directory>\n";
        cerr << " Live listening: " << argv[0] << " --listen [--session-ms 10000] [--verbose]\n";
        cerr << "   --verbose shows predictions, command decisions, and cooldown diagnostics.\n";
        cerr << "Example:\n"; 
        cerr << " " << argv[0] << " -f samples/stop_01.wav\n";
        cerr << " " << argv[0] << " -d wavSamples/\n";
        return 1;
    }

    if(!fs::exists(target_path)){
        cerr << "Error: Path does not exist: " << target_path << "\n";
        return 1;
    }
    if(fs::is_directory(target_path)){
        is_directory = true;
    }
    if(!port.empty()){
        if(!g_link.open(port)){
            cerr << "Continuing in dry-run mode (no bracelets).\n";
        }
    }
    if(is_directory){
        cout << "\nProcessing Directory: " << target_path << "\n";
        g_link.setCooldownMs(0);
        int count = 0;
        for(const auto& entry : fs::directory_iterator(target_path)){
            if(entry.is_regular_file() && entry.path().extension() == ".wav"){
                classify_file(entry.path().string(), false);
                count++;
                if(g_link.isOpen()){
                    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
                }
            }
            
        }
        cout << "\nCompleted processing " << count << " files.\n";
    }
    else{
        classify_file(target_path, true);
    }
    return 0;
}
