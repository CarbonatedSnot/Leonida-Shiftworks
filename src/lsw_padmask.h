#pragma once
#include <cstddef>
#include <cstdint>

namespace lsw::padmask {

struct Site {
    uintptr_t entry = 0;
    const uint8_t* bytes = nullptr;
    size_t len = 0;
};
struct Info {
    bool installed = false;
    uint64_t xinput = 0;
    uint64_t sdl = 0;
    uint16_t buttons = 0;
};

bool install(char* why, int cap);
bool attachAt(const Site& xinput, const Site& sdl, char* why, int cap);
void uninstall();
void arm(uint16_t buttons);
Info info();

}  // namespace lsw::padmask
