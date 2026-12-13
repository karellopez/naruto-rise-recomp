// The game's content calls, in the log (diagnosis of the DLC packs): the XDK
// wrappers of XamContentCreateEx (822DE038), XamContentClose (822DE0A8) and
// XamContentCreateEnumerator (822DE0C8). A few calls per fight; each line
// starts with "[narutorise] content".
#include <cstdint>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/content_manager.h>

#include "generated/default/narutorise_init.h"

namespace {

uint32_t Load32(const uint8_t* base, uint32_t address) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + address));
}

std::string GuestString(const uint8_t* base, uint32_t address, size_t limit) {
  if (!address) return "<null>";
  std::string text;
  for (size_t i = 0; i < limit; ++i) {
    const char c = static_cast<char>(base[address + i]);
    if (!c) break;
    text.push_back(c >= 32 && c < 127 ? c : '?');
  }
  return text;
}

std::string OpenPath(const std::string& root) {
  auto* kernel_state = REX_KERNEL_STATE();
  auto* content_manager = kernel_state ? kernel_state->content_manager() : nullptr;
  if (!content_manager) return "?";
  const auto path = content_manager->GetOpenPackagePath(root);
  return path.empty() ? std::string("-") : path.filename().string();
}

}  // namespace

extern "C" void __imp__sub_822DE038(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_822DE0A8(PPCContext& __restrict, uint8_t*);
extern "C" void __imp__sub_822DE0C8(PPCContext& __restrict, uint8_t*);

// r3 user, r4 root name, r5 XCONTENT_DATA (type +4, file name +0x108), r6 flags,
// r7 disposition, r8 license mask, overlapped at the caller's r1+84.
REX_HOOK_RAW(sub_822DE038) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr), data = ctx.r5.u32, flags = ctx.r6.u32;
  const uint32_t disposition = ctx.r7.u32, license = ctx.r8.u32;
  const uint32_t overlapped = Load32(base, ctx.r1.u32 + 84);
  const std::string root = GuestString(base, ctx.r4.u32, 64);
  const std::string file = data ? GuestString(base, data + 0x108, 42) : "<null>";
  const uint32_t type = data ? Load32(base, data + 4) : 0;
  const std::string open_before = OpenPath(root);
  __imp__sub_822DE038(ctx, base);
  REXLOG_INFO("[narutorise] content create: root='{}' file='{}' type={:#x} flags={:#x} overlapped={:#x} "
              "open_before={} result={:#x} disposition={} license={} open_after={} lr={:#x}",
              root, file, type, flags, overlapped, open_before, ctx.r3.u32,
              disposition && !overlapped ? Load32(base, disposition) : 0xFFFFFFFFu,
              license && !overlapped ? Load32(base, license) : 0xFFFFFFFFu, OpenPath(root), lr);
}

REX_HOOK_RAW(sub_822DE0A8) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr), overlapped = ctx.r4.u32;
  const std::string root = GuestString(base, ctx.r3.u32, 64);
  const std::string open_before = OpenPath(root);
  __imp__sub_822DE0A8(ctx, base);
  REXLOG_INFO("[narutorise] content close: root='{}' overlapped={:#x} open_before={} result={:#x} open_after={} "
              "lr={:#x}", root, overlapped, open_before, ctx.r3.u32, OpenPath(root), lr);
}

REX_HOOK_RAW(sub_822DE0C8) {
  const uint32_t lr = static_cast<uint32_t>(ctx.lr), user = ctx.r3.u32, device = ctx.r4.u32,
                 type = ctx.r5.u32, flags = ctx.r6.u32, items = ctx.r7.u32;
  __imp__sub_822DE0C8(ctx, base);
  REXLOG_INFO("[narutorise] content enumerate: user={} device={:#x} type={:#x} flags={:#x} items={} result={:#x} "
              "lr={:#x}", user, device, type, flags, items, ctx.r3.u32, lr);
}
