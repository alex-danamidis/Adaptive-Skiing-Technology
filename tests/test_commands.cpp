#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "third_party/doctest/doctest.h"

#include <vector>
#include "commands.h"

TEST_CASE("Selects the highest score before applying the confidence threshold") {
    std::vector<CommandPrediction> scores = {
        {"stop", 0.05f},
        {"left", 0.08f},
        {"noise", 0.02f},
        {"go", 0.80f},
        {"right", 0.04f},
        {"unknown", 0.01f}
    };

    CommandPrediction prediction = classifyCommand(scores);

    CHECK(prediction.label == "go");
    CHECK(prediction.confidence == 0.80f);
    CHECK(validateCommand(prediction) == Command::INVALID);
}

TEST_CASE("Rejects the highest score when confidence is too low") {
    std::vector<CommandPrediction> lowScores = {
        {"left", 0.30f},
        {"right", 0.40f},
        {"stop", 0.30f},
    };

    CommandPrediction lowPrediction = classifyCommand(lowScores);

    CHECK(lowPrediction.label == "right");
    CHECK(lowPrediction.confidence == 0.40f);
    CHECK(validateCommand(lowPrediction) == Command::INVALID);
}

TEST_CASE("Rejects an empty prediction") {
    std::vector<CommandPrediction> emptyScores = {};

    CommandPrediction emptyPrediction = classifyCommand(emptyScores);

    CHECK(emptyPrediction.label == "");
    CHECK(emptyPrediction.confidence == 0.0f);
    CHECK(validateCommand(emptyPrediction) == Command::INVALID);
}

TEST_CASE("Validates known labels at the confidence threshold") {
    CHECK(validateCommand({"go", 0.90f}) == Command::GO);
    CHECK(validateCommand({"stop", 0.90f}) == Command::STOP);
    CHECK(validateCommand({"left", 0.90f}) == Command::LEFT);
    CHECK(validateCommand({"right", 0.90f}) == Command::RIGHT);
}

TEST_CASE("Rejects non-command labels") {
    CHECK(validateCommand({"noise", 0.90f}) == Command::INVALID);
    CHECK(validateCommand({"unknown", 0.90f}) == Command::INVALID);
}

TEST_CASE("Enforces the 90 percent confidence boundary") {
    CHECK(validateCommand({"left", 0.89f}) == Command::INVALID);
    CHECK(validateCommand({"left", 0.90f}) == Command::LEFT);
}
