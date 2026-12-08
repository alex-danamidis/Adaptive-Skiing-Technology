#pragma once

#include <string>
#include <vector>

enum class Command {
    LEFT,
    RIGHT,
    STOP,
    GO,
    INVALID
};

inline constexpr unsigned kCommandCooldownMs = 1500;
constexpr bool waitsForCooldown(Command command) { return command != Command::STOP; }

// The instructor's command bytes map directly to the wrist codes 1 through 4.
constexpr char commandToByte(Command cmd) {
    switch (cmd) {
        case Command::LEFT: return '1';
        case Command::RIGHT: return '2';
        case Command::STOP: return '3';
        case Command::GO: return '4';
        default: return 0;
    }
}

constexpr Command commandFromByte(char byte) {
    switch (byte) {
        case '1': return Command::LEFT;
        case '2': return Command::RIGHT;
        case '3': return Command::STOP;
        case '4': return Command::GO;
        default: return Command::INVALID;
    }
}

// Rejection rearms a command. An eligible event stays seen even if cooldown suppresses it.
inline bool isNewCommand(Command command, Command& previous) {
    const bool fresh = command != Command::INVALID && command != previous;
    previous = command;
    return fresh;
}

struct CommandPrediction {
    std::string label;
    float confidence;
};

// Tied positive scores keep the first label in model order.
CommandPrediction classifyCommand(const std::vector<CommandPrediction>& scores);

Command validateCommand(const CommandPrediction& prediction);
