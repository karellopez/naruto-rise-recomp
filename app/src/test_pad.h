#pragma once

// In-game test tool (test_pad.cpp), all off unless its variables are set:
// NARUTORISE_PAD_REPLAY=<file>  player 1's controller comes from a step script
//                                (wait / press / hold / stick / shot / log / repeat),
//                                timed in game frames (own Swaps); the real pads are
//                                not read.
// NARUTORISE_PAD2_IDLE=1         a second controller, connected and idle (player 2);
//                                the script's "p2 ..." steps can press its buttons.
// NARUTORISE_SHOT_DIR=<dir>      where "shot <name>" saves the presented frame (PNG).
// NARUTORISE_SHOT_EVERY=<n>      also a half-size preview every n frames (auto-<frame>.png).
// Nothing reaches the desktop or other windows: the states are handed to the
// game's own input reads.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <rex/input/device_assignment.h>
#include <rex/input/input_driver.h>

namespace narutorise::testpad {
// NARUTORISE_PAD_REPLAY (loaded) or NARUTORISE_PAD2_IDLE is set.
bool Requested();
// True when player 1 comes from the script (the real devices are left out).
bool Scripted();
// The script's player 1 and / or the idle player 2.
std::unique_ptr<rex::input::InputDriver> Driver();
// Player 1 = the script, player 2 = the idle pad; the other users (or all of
// them, without a script, but player 2) go to real (may be null).
std::unique_ptr<rex::input::DeviceAssignment> Assignment(std::unique_ptr<rex::input::DeviceAssignment> real);
// Once per own Swap, on the guest thread: advances the script. A non-empty
// result names the shot to take of this frame's present (half: a preview).
std::string OnFrame(uint64_t swap, bool& half);
// The presented frame (B8G8R8A8 rows) as <NARUTORISE_SHOT_DIR>/<name>.png.
// skipped_draws: the native draws skipped so far (logged with the shot).
void SaveShot(const std::string& name, const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height,
              bool half, uint64_t skipped_draws);
}  // namespace narutorise::testpad
