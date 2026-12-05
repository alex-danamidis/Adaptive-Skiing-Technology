#include <iostream>
#include <cassert>
#include "haptic_link.h"

int main() {
    using Result = HapticLink::SendResult;
    assert(commandToByte(Command::LEFT) == '1');
    assert(commandToByte(Command::RIGHT) == '2');
    assert(commandToByte(Command::STOP) == '3');
    assert(commandToByte(Command::GO) == '4');

    HapticLink link;
    link.setCooldownMs(0);

    assert(link.send(Command::LEFT) == Result::Success);
    assert(link.send(Command::RIGHT) == Result::Success);
    assert(link.send(Command::STOP) == Result::Success);
    assert(link.send(Command::GO) == Result::Success);
    assert(link.send(Command::INVALID) == Result::Failed);

    // A long cooldown tests STOP bypass without sleeping.
    HapticLink cooldownLink;
    cooldownLink.setCooldownMs(60000);

    assert(cooldownLink.send(Command::LEFT) == Result::Success);
    assert(cooldownLink.send(Command::RIGHT) == Result::Suppressed);
    assert(cooldownLink.send(Command::STOP) == Result::Success);

    std::cout << "All haptics tests passed!\n";
    return 0;
}
