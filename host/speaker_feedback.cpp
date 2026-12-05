#include "speaker_feedback.h"

#include <cstdlib>
#include <iostream>
#include <string> 
#include <thread>

namespace {

    const char* spokenPhrase(Command cmd){
        switch (cmd) {
            case Command::LEFT: return "left";
            case Command::RIGHT: return "right";
            case Command::STOP: return "stop";
            case Command::GO: return "go";
            default: return nullptr;
        }
    }

    void runSpeechCommand(const std::string& phrase) {
        //for Windows
        #ifdef _WIN32
            const std::string psCmd =
            "powershell -NoProfile -NonInteractive -Command \""
            "Add-Type -AssemblyName System.Speech; "
            "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
            "$s.Speak('" + phrase + "');\" >nul 2>&1";
        
        //for Apple
        #elif __APPLE__
            const std::string macCmd = "say \"" + phrase + "\" >/dev/null 2>&1";
            std::system(macCmd.c_str());

        //for everything else, mainly Linux
        #else
    }       const std::string linuxCmd =
                "if command -v espeak-ng >/dev/null 2>&1; then "
                "espeak-ng \"" + phrase + "\" >/dev/null 2>&1; "
                "elif command -v spd-say >/dev/null 2>&1; then "
                "spd-say \"" + phrase + "\" >/dev/null 2>&1; "
                "else "
                "echo \"[speaker] install espeak-ng or speech-dispatcher for voice playback\" >&2; "
                "fi";
            std::system(linuxCmd.c_str());
        #endif
    }

}

void SpeakerFeedback::speakCommand(Command cmd) const {
    const char* word = spokenPhrase(cmd);
    if (word == nullptr) {
        return;
    }
    std::thread([phrase = std::string(word)] {
        runSpeechCommand(phrase);
    }).detach();
}        