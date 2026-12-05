#pragma once

#include <memory>

enum class Key { None, Space, Quit, Error };

// The calling thread owns terminal settings and restores them when the keyboard closes.
class Keyboard {
public:
    Keyboard();
    ~Keyboard();

    bool open();
    Key read(bool allowSpace = true);
    Key discardQueuedSpace();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
