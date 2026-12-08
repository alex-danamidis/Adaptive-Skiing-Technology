#pragma once

#include "commands.h"

class SpeakerFeedback {
public:
    //Speaks the recognized command out loud through the laptop speaker without interferring with the microphone, hopefully
    void speakCommand(Command cmd) const;

};