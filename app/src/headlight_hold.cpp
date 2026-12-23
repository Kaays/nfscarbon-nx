// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: the second headlight of a race stays with its car.
//
// The world is lit by two headlights: the player's, and one of another racer. The game picks that racer anew every
// frame: the first car of its list that is a racer, is drawn, is not hidden and has its lights on. In races the first
// one has its hidden byte (+96) set for one frame every three seconds (the console's log, 2026-12-23), and for that frame the light is another car's, 30 to 450
// metres away: the road and the walls around the player flash (the constants of the headlight pass, recorded on the
// console 2026-12-18; the "random car flashing its headlights").
//
// Here the choice is taken over when it has lasted kSettle frames. Until then the headlight stays with the car it had,
// where that car is now, or, if the car has left the list, where it was. The renderer of v1.x did this on the shaders'
// constants (carbon_gpu_headlight_guard); this is where the light comes from, so no shader has to be known.
//
// Not a hook: tools/prefetch_hints.py puts the call into the recompiled function, between the choice and its use, where
// its instructions are the same in every edition.

#include <cstdint>
#include <cstring>

namespace {

constexpr uint32_t kSettle = 6;  // frames in a row a new choice must last

inline uint32_t Word(const uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}
inline void PutWord(uint8_t* base, uint32_t a, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + a, &v, 4);
}

// What the game keeps of a car to draw.
constexpr uint32_t kDrawn = 36;    // 2 and more: drawn
constexpr uint32_t kPlace = 48;    // -> its matrix
constexpr uint32_t kDriver = 60;   // -> +1144: 0 the player, 2 a racer
constexpr uint32_t kLights = 64;   // -> +12484: bits 0 and 1, the lights are on
constexpr uint32_t kHidden = 96;   // a byte
constexpr uint32_t kDriverKind = 1144, kLightBits = 12484;

struct State {
  uint32_t car = 0;      // the racer whose headlight it is; 0: none
  uint32_t waiting = 0;  // frames another choice has lasted
  uint32_t held = 0;     // for the log
};
State g_state;

bool InList(const uint8_t* base, uint32_t list, uint32_t car) {
  const uint32_t first = Word(base, list + 4), count = Word(base, list + 12);
  for (uint32_t i = 0; i < count && i < 256; ++i) {
    if (Word(base, first + i * 4) == car) return true;
  }
  return false;
}

}  // namespace

void nfscarbon_headlight_log(const uint8_t* base, uint32_t car, bool in_list, uint32_t held);
bool nfscarbon_headlight_on();

// 'frame': the function's stack frame, +80 and +84 the racers it chose; 'taken': how many of the two headlights are
// players' already. 'list': the cars (+4 their pointers, +12 how many). Returns 'taken', or 2 to leave both as they are.
extern "C" uint32_t nfscarbon_headlight_hold(uint8_t* base, uint32_t frame, uint32_t taken, uint32_t list) noexcept {
  State& s = g_state;
  if (taken != 1 || !nfscarbon_headlight_on()) {
    s.car = s.waiting = 0;
    return taken;
  }
  const uint32_t chosen = Word(base, frame + 80);
  if (!s.car || chosen == s.car || ++s.waiting >= kSettle) {
    s.car = chosen;
    s.waiting = 0;
    return taken;
  }
  const bool in_list = InList(base, list, s.car);
  if (++s.held <= 16 || (s.held & (s.held - 1)) == 0) nfscarbon_headlight_log(base, s.car, in_list, s.held);
  if (!in_list) return 2;
  const uint32_t driver = Word(base, s.car + kDriver);
  if (!Word(base, s.car + kPlace) || !Word(base, s.car + kLights) || !driver || Word(base, driver + kDriverKind) != 2)
    return 2;
  PutWord(base, frame + 80, s.car);
  return taken;
}

#ifndef NFSCARBON_HEADLIGHT_HOLD_TEST
#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(nfscarbon_headlight_hold, true, "Carbon",
                    "The second headlight of a race (another racer's) stays with its car when the game gives it to "
                    "another one for a frame or two. false = as the game does: a flash about every 3 seconds");

bool nfscarbon_headlight_on() { return REXCVAR_GET(nfscarbon_headlight_hold); }

[[gnu::noinline, gnu::cold]] void nfscarbon_headlight_log(const uint8_t* base, uint32_t car, bool in_list,
                                                          uint32_t held) {
  if (!in_list) {
    REXLOG_INFO("[headlight] {} frames kept (nfscarbon_headlight_hold); this one: car {:08X} has left the list", held,
                car);
    return;
  }
  const uint32_t lights = Word(base, car + kLights);
  REXLOG_INFO("[headlight] {} frames kept (nfscarbon_headlight_hold); this one: car {:08X} drawn {}, hidden {}, lights "
              "{:X}", held, car, Word(base, car + kDrawn), base[car + kHidden],
              lights ? Word(base, lights + kLightBits) : 0u);
}
#endif
