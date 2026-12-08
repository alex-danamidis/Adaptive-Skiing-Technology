#pragma once

#include <utility>
#include "keyboard_input.h"

class HapticLink;
class MicrophoneCapture;
class SpeakerFeedback;

// The bool is true on communication failure, which ends embedded live mode.
std::pair<Key, bool> listenEmbeddedSession(Keyboard& keyboard, MicrophoneCapture& capture,
                                           HapticLink& link, const SpeakerFeedback& speaker,
                                           bool verbose);
