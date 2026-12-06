#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "third_party/doctest/doctest.h"

#include "haptic_link.h"

TEST_CASE("Maps commands to serial bytes") {
    CHECK(commandToByte(Command::LEFT) == '1');
    CHECK(commandToByte(Command::RIGHT) == '2');
    CHECK(commandToByte(Command::STOP) == '3');
    CHECK(commandToByte(Command::GO) == '4');
}

TEST_CASE("Dry run accepts mapped commands and rejects invalid commands") {
    using Result = HapticLink::SendResult;
    HapticLink link;
    link.setCooldownMs(0);

    CHECK(link.send(Command::LEFT) == Result::Success);
    CHECK(link.send(Command::RIGHT) == Result::Success);
    CHECK(link.send(Command::STOP) == Result::Success);
    CHECK(link.send(Command::GO) == Result::Success);
    CHECK(link.send(Command::INVALID) == Result::Failed);
}

TEST_CASE("Cooldown suppresses movement commands and lets STOP through") {
    using Result = HapticLink::SendResult;
    // A long cooldown tests STOP bypass without sleeping.
    HapticLink cooldownLink;
    cooldownLink.setCooldownMs(60000);

    REQUIRE(cooldownLink.send(Command::LEFT) == Result::Success);
    CHECK(cooldownLink.send(Command::RIGHT) == Result::Suppressed);
    CHECK(cooldownLink.send(Command::STOP) == Result::Success);
}
