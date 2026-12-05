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

struct CommandPrediction {
    std::string label;
    float confidence;
};

// Tied positive scores keep the first label in model order.
CommandPrediction classifyCommand(const std::vector<CommandPrediction>& scores);

Command validateCommand(const CommandPrediction& prediction);
