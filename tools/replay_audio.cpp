#include "audio_inference.h"
#include "third_party/miniaudio/miniaudio.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct ReplayOptions {
    std::size_t leadMs = 0;
    std::size_t gapMs = 0;
    std::size_t tailMs = 0;
    std::vector<fs::path> files;
};

void printUsage(std::ostream& out) {
    out << "Usage: replay_audio [--lead-ms N] [--gap-ms N] [--tail-ms N] [input.wav ...]\n"
        << "Supply WAV files in playback order or use --lead-ms alone to replay silence.\n";
}

bool parseOptions(int argc, char** argv, ReplayOptions& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--") {
            for (++i; i < argc; ++i) {
                options.files.emplace_back(argv[i]);
            }
            break;
        }

        std::size_t* milliseconds = nullptr;
        if (arg == "--lead-ms") {
            milliseconds = &options.leadMs;
        } else if (arg == "--gap-ms") {
            milliseconds = &options.gapMs;
        } else if (arg == "--tail-ms") {
            milliseconds = &options.tailMs;
        } else if (!arg.empty() && arg.front() != '-') {
            options.files.emplace_back(argv[i]);
            continue;
        } else {
            return false;
        }

        if (++i == argc) {
            return false;
        }
        const std::string_view value = argv[i];
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, *milliseconds);
        if (parsed.ec != std::errc{} || parsed.ptr != end ||
            *milliseconds > std::numeric_limits<std::size_t>::max() / audioModelInfo().sampleRate) {
            return false;
        }
    }
    return !options.files.empty() || options.leadMs != 0 || options.tailMs != 0;
}

void appendSilence(std::vector<std::int16_t>& samples, std::size_t milliseconds) {
    samples.insert(samples.end(), milliseconds * audioModelInfo().sampleRate / 1000, 0);
}

bool appendWav(const fs::path& path, std::vector<std::int16_t>& samples) {
    auto config = ma_decoder_config_init_default();
    config.encodingFormat = ma_encoding_format_wav;
    ma_decoder decoder;
#ifdef _WIN32
    auto status = ma_decoder_init_file_w(path.c_str(), &config, &decoder);
#else
    auto status = ma_decoder_init_file(path.c_str(), &config, &decoder);
#endif
    if (status != MA_SUCCESS) {
        std::cerr << "Could not open " << path << ": " << ma_result_description(status) << '\n';
        return false;
    }
    const std::unique_ptr<ma_decoder, decltype(&ma_decoder_uninit)> decoderHandle(&decoder, ma_decoder_uninit);

    // Keep the decoder's native format so replay cannot silently resample or downmix the input.
    ma_format format;
    ma_uint32 channels, rate;
    if (ma_decoder_get_data_format(&decoder, &format, &channels, &rate, nullptr, 0) != MA_SUCCESS ||
        format != ma_format_s16 || channels != 1 || rate != audioModelInfo().sampleRate) {
        std::cerr << path << " must decode to " << audioModelInfo().sampleRate << " Hz mono PCM16.\n";
        return false;
    }

    const auto start = samples.size();
    std::int16_t chunk[4096];
    do {
        ma_uint64 framesRead = 0;
        status = ma_decoder_read_pcm_frames(&decoder, chunk, std::size(chunk), &framesRead);
        samples.insert(samples.end(), chunk, chunk + framesRead);
        if (status == MA_SUCCESS && framesRead == 0) {
            status = MA_AT_END;
        }
    } while (status == MA_SUCCESS);

    if (status != MA_AT_END || samples.size() == start) {
        std::cerr << "Could not read audio from " << path << ": " << ma_result_description(status) << '\n';
        return false;
    }
    return true;
}

void printRow(const char* mode, std::size_t end, const AudioInferenceResult& result, double wallMicros) {
    const auto& model = audioModelInfo();
    std::cout << mode << ',' << end << ',' << 1000.0 * end / model.sampleRate << ',';
    if (result.status == AudioInferenceStatus::Prediction) {
        const auto best = std::max_element(result.scores.begin(), result.scores.end());
        std::cout << "prediction," << model.labels[best - result.scores.begin()] << ',' << *best;
        for (float score : result.scores) {
            std::cout << ',' << score;
        }
    } else {
        std::cout << "warming_up,,";
        for (std::size_t i = 0; i < model.labels.size(); ++i) {
            std::cout << ',';
        }
    }
    std::cout << ',' << result.dspMicros << ',' << result.inferenceMicros << ',' << wallMicros << '\n';
}

bool replay(const std::vector<std::int16_t>& samples, bool continuous) {
    const auto& model = audioModelInfo();
    const char* mode = continuous ? "continuous" : "full_window";
    if (continuous && !beginContinuousSession()) {
        std::cerr << "Could not start the continuous replay session.\n";
        return false;
    }

    std::size_t warmup = 0;
    const auto inputSize = continuous ? model.sliceSamples : model.windowSamples;
    std::vector<double> predictionTimes;
    // Advance both modes by one slice so their predictions align by window-end sample.
    for (std::size_t end = inputSize; end <= samples.size(); end += model.sliceSamples) {
        const auto* input = samples.data() + end - inputSize;
        const auto start = Clock::now();
        const auto result = continuous ? classifySlice(input, inputSize) : classifyWindow(input, inputSize);
        const double wallMicros = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        if (result.status == AudioInferenceStatus::Error) {
            std::cerr << mode << " failed at sample " << end << " (adapter error "
                      << static_cast<int>(result.error) << ", SDK status " << result.sdkError << ").\n";
            endContinuousSession();
            return false;
        }
        const bool warmingUp = result.status == AudioInferenceStatus::WarmingUp;
        if (warmingUp != (continuous && end < model.windowSamples)) {
            std::cerr << "Unexpected " << mode << " warm-up status at sample " << end << ".\n";
            endContinuousSession();
            return false;
        }
        warmup += warmingUp;
        if (!warmingUp) {
            predictionTimes.push_back(wallMicros);
        }
        printRow(mode, end, result, wallMicros);
    }
    if (continuous) {
        endContinuousSession();
    }
    std::sort(predictionTimes.begin(), predictionTimes.end());
    const auto count = predictionTimes.size();
    const double sliceMicros = 1000000.0 * model.sliceSamples / model.sampleRate;
    const auto p95 = (count * 95 + 99) / 100 - 1;
    const double median = (predictionTimes[(count - 1) / 2] + predictionTimes[count / 2]) / 2;
    const auto overBudget = predictionTimes.end() -
                            std::upper_bound(predictionTimes.begin(), predictionTimes.end(), sliceMicros);
    std::cerr << mode << " warm-up slices " << warmup << ", predictions " << count
              << ", wall time (us) median " << median << ", p95 " << predictionTimes[p95]
              << ", max " << predictionTimes.back() << ", over slice budget " << overBudget << '\n';
    return true;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    ReplayOptions options;
    if (!parseOptions(argc, argv, options)) {
        printUsage(std::cerr);
        return 2;
    }

    try {
        std::vector<std::int16_t> samples;
        appendSilence(samples, options.leadMs);
        for (std::size_t i = 0; i < options.files.size(); ++i) {
            if (i != 0) {
                appendSilence(samples, options.gapMs);
            }
            std::cerr << options.files[i] << " starts at sample " << samples.size() << '\n';
            if (!appendWav(options.files[i], samples)) {
                return 1;
            }
        }
        appendSilence(samples, options.tailMs);

        const auto& model = audioModelInfo();
        if (samples.size() < model.windowSamples) {
            std::cerr << "Replay needs at least one full model window of " << model.windowSamples << " samples.\n";
            return 1;
        }
        std::cerr << "Timeline samples " << samples.size() << ", incomplete tail excluded "
                  << samples.size() % model.sliceSamples << '\n';
        std::cout << std::fixed << std::setprecision(6) << "mode,end_sample,end_ms,status,label,confidence";
        for (const char* label : model.labels) {
            std::cout << ',' << label;
        }
        std::cout << ",dsp_us,inference_us,wall_us\n";
        return replay(samples, true) && replay(samples, false) ? 0 : 1;
    } catch (const std::exception& error) {
        endContinuousSession();
        std::cerr << "Replay failed: " << error.what() << '\n';
        return 1;
    }
}
