// narutorise - in-game test tool: a controller step script for player 1,
// an idle player 2 and screenshots of the presented frame. See test_pad.h.
//
// Script format (NARUTORISE_PAD_REPLAY), one step per line, '#' starts a comment.
// Times are game frames (own Swaps of the game, about 60 per second):
//   wait <frames>                     neutral pad
//   press <buttons> [frames=6] [gap=6] hold, then neutral for gap frames
//   hold <buttons> <frames>           hold, no gap
//   stick <L|R> <x> <y> <frames> [buttons]   x, y in -1..1 (y up), buttons optional
//   sticks <lx> <ly> <rx> <ry> <frames> [buttons]   both sticks at once
//   shot <name>                       save this frame as <NARUTORISE_SHOT_DIR>/<name>.png
//                                     ("%f" in the name becomes the frame number)
//   log <text>                        a line in the log
//   repeat <n> ... end                the steps between, n times (nested allowed)
//   p2 <press|hold|stick|wait> ...    the same step for player 2 (needs NARUTORISE_PAD2_IDLE=1);
//                                     player 1 is neutral meanwhile. Player 2 is idle otherwise.
// Buttons: A B X Y LB RB LT RT START BACK LS RS UP DOWN LEFT RIGHT, joined by '+'
// (e.g. LT+RT+X); "none" is neutral. Each step is logged as it runs
// ("[narutorise] pad script: frame F step S/N (line L): ...").
#include "test_pad.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <rex/input/input.h>
#include <rex/logging.h>

namespace narutorise::testpad {
namespace {

using rex::X_RESULT;
using rex::X_STATUS;
using rex::input::DeviceId;
using rex::input::DeviceInfo;
using rex::input::X_INPUT_CAPABILITIES;
using rex::input::X_INPUT_KEYSTROKE;
using rex::input::X_INPUT_STATE;
using rex::input::X_INPUT_VIBRATION;

constexpr DeviceId kPlayer1 = DeviceId(0x7E570001);
constexpr DeviceId kPlayer2 = DeviceId(0x7E570002);

const char* Variable(const char* name) {
  const char* value = std::getenv(name);
  return value && *value ? value : nullptr;
}

struct Pad {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

struct Step {
  enum Kind { kPad, kShot, kLog } kind = kPad;
  uint32_t frames = 0;
  Pad pad;
  int player = 0;
  std::string text;  // shot name, log text, or the step as written
  int line = 0;
};

bool ParseButtons(const std::string& text, Pad& pad) {
  static const std::pair<const char*, uint16_t> kNames[] = {
      {"UP", 0x0001}, {"DOWN", 0x0002}, {"LEFT", 0x0004}, {"RIGHT", 0x0008}, {"START", 0x0010},
      {"BACK", 0x0020}, {"LS", 0x0040}, {"RS", 0x0080}, {"LB", 0x0100}, {"RB", 0x0200},
      {"A", 0x1000}, {"B", 0x2000}, {"X", 0x4000}, {"Y", 0x8000}};
  std::string upper = text;
  for (auto& c : upper) c = char(std::toupper(uint8_t(c)));
  if (upper == "NONE") return true;
  std::stringstream parts(upper);
  std::string part;
  while (std::getline(parts, part, '+')) {
    if (part == "LT") { pad.lt = 255; continue; }
    if (part == "RT") { pad.rt = 255; continue; }
    bool found = false;
    for (const auto& [name, bit] : kNames)
      if (part == name) { pad.buttons |= bit; found = true; }
    if (!found) return false;
  }
  return true;
}

int16_t Axis(double v) { return int16_t(std::lround(std::clamp(v, -1.0, 1.0) * 32767.0)); }

class Script {
 public:
  bool Load(const std::string& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot read the file"; return false; }
    std::string raw;
    int line_no = 0;
    std::vector<std::pair<size_t, uint32_t>> repeats;  // (first step, count)
    while (std::getline(in, raw)) {
      ++line_no;
      if (auto hash = raw.find('#'); hash != std::string::npos) raw.resize(hash);
      std::istringstream f(raw);
      std::string op;
      if (!(f >> op)) continue;
      for (auto& c : op) c = char(std::tolower(uint8_t(c)));
      Step s;
      s.line = line_no;
      if (op == "p2") {
        s.player = 1;
        if (!(f >> op)) { error = "line " + std::to_string(line_no) + ": p2 <step>"; return false; }
        for (auto& c : op) c = char(std::tolower(uint8_t(c)));
        if (op != "press" && op != "hold" && op != "stick" && op != "sticks" && op != "wait") {
          error = "line " + std::to_string(line_no) + ": p2 takes press, hold, stick(s) or wait";
          return false;
        }
      }
      std::string rest;
      std::getline(f >> std::ws, rest);
      while (!rest.empty() && (rest.back() == '\r' || rest.back() == ' ')) rest.pop_back();
      s.text = std::string(s.player ? "p2 " : "") + op + (rest.empty() ? "" : " " + rest);
      std::istringstream a(rest);
      const auto bad = [&](const char* why) {
        error = "line " + std::to_string(line_no) + ": " + why + " (" + s.text + ")";
        return false;
      };
      if (op == "wait") {
        if (!(a >> s.frames)) return bad("wait <frames>");
        steps_.push_back(s);
      } else if (op == "press" || op == "hold") {
        std::string buttons;
        uint32_t frames = 6, gap = 6;
        if (!(a >> buttons) || !ParseButtons(buttons, s.pad)) return bad("unknown buttons");
        if (op == "hold" && !(a >> frames)) return bad("hold <buttons> <frames>");
        if (op == "press") { if (a >> frames) { if (!(a >> gap)) gap = 6; } else frames = 6; }
        s.frames = frames;
        steps_.push_back(s);
        if (op == "press" && gap) {
          Step g;
          g.frames = gap;
          g.player = s.player;
          g.line = line_no;
          g.text = "(release)";
          steps_.push_back(g);
        }
      } else if (op == "stick") {
        std::string which, buttons;
        double x = 0, y = 0;
        if (!(a >> which >> x >> y >> s.frames)) return bad("stick <L|R> <x> <y> <frames> [buttons]");
        if (a >> buttons && !ParseButtons(buttons, s.pad)) return bad("unknown buttons");
        if (which == "L" || which == "l") { s.pad.lx = Axis(x); s.pad.ly = Axis(y); }
        else if (which == "R" || which == "r") { s.pad.rx = Axis(x); s.pad.ry = Axis(y); }
        else return bad("stick L or R");
        steps_.push_back(s);
      } else if (op == "sticks") {
        std::string buttons;
        double lx = 0, ly = 0, rx = 0, ry = 0;
        if (!(a >> lx >> ly >> rx >> ry >> s.frames)) return bad("sticks <lx> <ly> <rx> <ry> <frames> [buttons]");
        if (a >> buttons && !ParseButtons(buttons, s.pad)) return bad("unknown buttons");
        s.pad.lx = Axis(lx); s.pad.ly = Axis(ly); s.pad.rx = Axis(rx); s.pad.ry = Axis(ry);
        steps_.push_back(s);
      } else if (op == "shot") {
        if (rest.empty() || rest.find('/') != std::string::npos || rest.find("..") != std::string::npos)
          return bad("shot <name>");
        s.kind = Step::kShot;
        s.text = rest;
        steps_.push_back(s);
      } else if (op == "log") {
        s.kind = Step::kLog;
        s.text = rest;
        steps_.push_back(s);
      } else if (op == "repeat") {
        uint32_t n = 0;
        if (!(a >> n) || !n) return bad("repeat <n>");
        repeats.emplace_back(steps_.size(), n);
      } else if (op == "end") {
        if (repeats.empty()) return bad("end without repeat");
        auto [first, n] = repeats.back();
        repeats.pop_back();
        const std::vector<Step> body(steps_.begin() + first, steps_.end());
        for (uint32_t i = 1; i < n; ++i) steps_.insert(steps_.end(), body.begin(), body.end());
      } else {
        return bad("unknown step");
      }
    }
    if (!repeats.empty()) { error = "repeat without end"; return false; }
    return true;
  }

  size_t size() const { return steps_.size(); }

  // Once per own Swap: the pad for the next frame, and a shot of this one.
  std::string Advance(uint64_t swap) {
    std::lock_guard lock(mutex_);
    for (;;) {
      if (index_ >= steps_.size()) {
        if (!ended_) {
          ended_ = true;
          pad_[0] = pad_[1] = {};
          ++packet_[0]; ++packet_[1];
          REXLOG_INFO("[narutorise] pad script: frame {} end of the script ({} steps)", swap, steps_.size());
        }
        return {};
      }
      Step& s = steps_[index_];
      if (!entered_) {
        entered_ = true;
        left_ = s.frames;
        if (s.kind != Step::kPad || s.text != "(release)")
          REXLOG_INFO("[narutorise] pad script: frame {} step {}/{} (line {}): {}", swap, index_ + 1, steps_.size(),
                      s.line, s.kind == Step::kShot ? "shot " + s.text : s.kind == Step::kLog ? "log " + s.text : s.text);
        if (s.kind == Step::kShot) {  // "%f" in the name: the frame number (shots in a repeat).
          ++index_;
          entered_ = false;
          std::string name = s.text;
          if (auto at = name.find("%f"); at != std::string::npos) name.replace(at, 2, fmt::format("{:06}", swap));
          return name;
        }
        if (s.kind == Step::kLog) { ++index_; entered_ = false; continue; }
        pad_[s.player] = s.pad;
        pad_[1 - s.player] = {};
        ++packet_[0]; ++packet_[1];
      }
      if (left_ == 0) { ++index_; entered_ = false; continue; }
      --left_;
      return {};
    }
  }

  Pad Current(int player, uint32_t& packet) {
    std::lock_guard lock(mutex_);
    packet = packet_[player];
    return pad_[player];
  }

 private:
  std::vector<Step> steps_;
  std::mutex mutex_;
  size_t index_ = 0;
  bool entered_ = false, ended_ = false;
  uint32_t left_ = 0, packet_[2] = {1, 1};
  Pad pad_[2];
};

struct Tool {
  bool loaded = false, pad2 = false;
  uint64_t every = 0;
  std::string shot_dir;
  Script script;
  std::mutex frame_mutex;
  uint64_t last_swap = 0;
};

Tool& State() {
  static Tool* tool = [] {
    auto* t = new Tool;
    t->pad2 = Variable("NARUTORISE_PAD2_IDLE") && std::string(Variable("NARUTORISE_PAD2_IDLE")) == "1";
    if (const char* dir = Variable("NARUTORISE_SHOT_DIR")) t->shot_dir = dir;
    if (const char* every = Variable("NARUTORISE_SHOT_EVERY")) t->every = std::strtoull(every, nullptr, 10);
    if (const char* path = Variable("NARUTORISE_PAD_REPLAY")) {
      std::string error;
      t->loaded = t->script.Load(path, error);
      if (t->loaded)
        REXLOG_INFO("[narutorise] pad script: {} ({} steps); player 1 comes from the script, the real pads are not read",
                    path, t->script.size());
      else
        REXLOG_ERROR("[narutorise] pad script: {} not loaded ({})", path, error);
    }
    if (t->pad2) REXLOG_INFO("[narutorise] pad script: player 2 is an idle virtual controller");
    if (!t->shot_dir.empty()) REXLOG_INFO("[narutorise] pad script: shots to {}", t->shot_dir);
    return t;
  }();
  return *tool;
}

class TestDriver final : public rex::input::InputDriver {
 public:
  TestDriver() : InputDriver(nullptr, 0) {}
  X_STATUS Setup() override { return X_STATUS_SUCCESS; }
  void EnumerateDevices(std::vector<DeviceInfo>& out) override {
    auto& t = State();
    if (t.loaded) {
      DeviceInfo info;
      info.id = kPlayer1;
      info.name = "Test script (player 1)";
      info.synthetic = true;  // No ordinal taken from the real pads.
      out.push_back(info);
    }
    if (t.pad2) {
      DeviceInfo info;
      info.id = kPlayer2;
      info.name = "Test idle pad (player 2)";
      info.synthetic = true;
      out.push_back(info);
    }
  }
  X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE* out) override {
    auto& t = State();
    Pad pad;
    uint32_t packet = 1;
    if (id == kPlayer1 && t.loaded) pad = t.script.Current(0, packet);
    else if (id == kPlayer2 && t.pad2) { if (t.loaded) pad = t.script.Current(1, packet); }
    else return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out) {
      std::memset(out, 0, sizeof(*out));
      out->packet_number = packet;
      out->gamepad.buttons = pad.buttons;
      out->gamepad.left_trigger = pad.lt;
      out->gamepad.right_trigger = pad.rt;
      out->gamepad.thumb_lx = pad.lx;
      out->gamepad.thumb_ly = pad.ly;
      out->gamepad.thumb_rx = pad.rx;
      out->gamepad.thumb_ry = pad.ry;
    }
    return X_ERROR_SUCCESS;
  }
  X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t, X_INPUT_CAPABILITIES* out) override {
    if (id != kPlayer1 && id != kPlayer2) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out) {  // A standard gamepad, as the SDK's NOP driver reports it.
      std::memset(out, 0, sizeof(*out));
      out->type = 0x01;
      out->sub_type = 0x01;
      out->gamepad.buttons = 0xFFFF;
      out->gamepad.left_trigger = 0xFF;
      out->gamepad.right_trigger = 0xFF;
      out->gamepad.thumb_lx = int16_t(0x7FFF);
      out->gamepad.thumb_ly = int16_t(0x7FFF);
      out->gamepad.thumb_rx = int16_t(0x7FFF);
      out->gamepad.thumb_ry = int16_t(0x7FFF);
      out->vibration.left_motor_speed = 0xFFFF;
      out->vibration.right_motor_speed = 0xFFFF;
    }
    return X_ERROR_SUCCESS;
  }
  X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION*) override {
    return id == kPlayer1 || id == kPlayer2 ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }
  X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t, X_INPUT_KEYSTROKE*) override {
    return id == kPlayer1 || id == kPlayer2 ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
  }
};

class TestAssignment final : public rex::input::DeviceAssignment {
 public:
  explicit TestAssignment(std::unique_ptr<rex::input::DeviceAssignment> real) : real_(std::move(real)) {}
  void OnDevicesChanged(const std::vector<DeviceInfo>& devices) override {
    std::vector<DeviceInfo> others;
    for (const auto& d : devices)
      if (d.id != kPlayer1 && d.id != kPlayer2) others.push_back(d);
    if (real_) real_->OnDevicesChanged(others);
  }
  void DevicesForUser(uint32_t user, std::vector<DeviceId>& out) const override {
    out.clear();
    auto& t = State();
    if (user == 0 && t.loaded) { out.push_back(kPlayer1); return; }
    if (user == 1 && t.pad2) { out.push_back(kPlayer2); return; }
    if (real_ && !t.loaded) real_->DevicesForUser(user, out);
  }

 private:
  std::unique_ptr<rex::input::DeviceAssignment> real_;
};

// PNG writer without a compressor: stored deflate blocks (about 3 MB a 1280x800 frame).
uint32_t Crc(const uint8_t* p, size_t n, uint32_t c) {
  static const auto table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t v = i;
      for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
      t[i] = v;
    }
    return t;
  }();
  for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
  return c;
}

void Put32(std::vector<uint8_t>& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(v >> s));
}

void Chunk(std::vector<uint8_t>& file, const char* type, const std::vector<uint8_t>& data) {
  Put32(file, uint32_t(data.size()));
  const size_t start = file.size();
  file.insert(file.end(), type, type + 4);
  file.insert(file.end(), data.begin(), data.end());
  Put32(file, Crc(file.data() + start, file.size() - start, 0xFFFFFFFFu) ^ 0xFFFFFFFFu);
}

bool WritePng(const std::string& path, const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
  std::vector<uint8_t> raw;
  raw.reserve(size_t(h) * (1 + 3 * size_t(w)));
  for (uint32_t y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgb.begin() + size_t(y) * w * 3, rgb.begin() + size_t(y + 1) * w * 3);
  }
  std::vector<uint8_t> z{0x78, 0x01};
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
  for (size_t at = 0; at < raw.size() || at == 0;) {
    const size_t n = std::min<size_t>(65535, raw.size() - at);
    const bool last = at + n >= raw.size();
    z.push_back(last ? 1 : 0);
    z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8));
    z.push_back(uint8_t(~n)); z.push_back(uint8_t(~n >> 8));
    z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
    at += n;
    if (last) break;
  }
  Put32(z, (b << 16) | a);
  std::vector<uint8_t> file{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::vector<uint8_t> ihdr;
  Put32(ihdr, w); Put32(ihdr, h);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  Chunk(file, "IHDR", ihdr);
  Chunk(file, "IDAT", z);
  Chunk(file, "IEND", {});
  std::FILE* out = std::fopen(path.c_str(), "wb");
  if (!out) return false;
  const bool ok = std::fwrite(file.data(), 1, file.size(), out) == file.size();
  return std::fclose(out) == 0 && ok;
}

}  // namespace

bool Requested() {
  auto& t = State();
  return t.loaded || t.pad2;
}

bool Scripted() { return State().loaded; }

std::unique_ptr<rex::input::InputDriver> Driver() { return std::make_unique<TestDriver>(); }

std::unique_ptr<rex::input::DeviceAssignment> Assignment(std::unique_ptr<rex::input::DeviceAssignment> real) {
  return std::make_unique<TestAssignment>(std::move(real));
}

std::string OnFrame(uint64_t swap, bool& half) {
  half = false;
  auto& t = State();
  {
    std::lock_guard lock(t.frame_mutex);
    if (swap <= t.last_swap) return {};
    t.last_swap = swap;
  }
  std::string shot = t.loaded ? t.script.Advance(swap) : std::string();
  if (shot.empty() && t.every && swap % t.every == 0 && !t.shot_dir.empty()) {
    half = true;
    shot = "auto-" + std::to_string(swap);
  }
  return t.shot_dir.empty() ? std::string() : shot;
}

void SaveShot(const std::string& name, const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height, bool half,
              uint64_t skipped_draws) {
  auto& t = State();
  if (t.shot_dir.empty() || bgra.size() < size_t(width) * height * 4 || !width || !height) {
    REXLOG_ERROR("[narutorise] pad script: shot {} not taken (no frame read back)", name);
    return;
  }
  const uint32_t step = half ? 2 : 1, w = width / step, h = height / step;
  std::vector<uint8_t> rgb(size_t(w) * h * 3);
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      const uint8_t* p = bgra.data() + (size_t(y * step) * width + x * step) * 4;
      uint8_t* q = rgb.data() + (size_t(y) * w + x) * 3;
      q[0] = p[2]; q[1] = p[1]; q[2] = p[0];
    }
  const std::string path = t.shot_dir + "/" + name + ".png";
  const bool ok = WritePng(path, rgb, w, h);
  if (half) return;
  if (ok) REXLOG_INFO("[narutorise] pad script: shot {} saved ({}x{}); native draws skipped so far: {}", path, w, h,
                      skipped_draws);
  else REXLOG_ERROR("[narutorise] pad script: shot {} could not be written", path);
}

}  // namespace narutorise::testpad
