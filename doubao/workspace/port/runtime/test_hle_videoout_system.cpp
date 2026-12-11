// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_videoout_system_divax.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <vector>

using namespace divaft;

namespace {
int failures = 0;
#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { std::printf("  FAIL: %d: %s\n", __LINE__, #__VA_ARGS__); ++failures; } \
    else std::printf("  ok:   %s\n", #__VA_ARGS__); \
  } while (0)

uint64_t Error(uint32_t code) { return static_cast<uint64_t>(std::bit_cast<int32_t>(code)); }
uint64_t Ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }
template <typename T> T Read(const uint8_t* p) {
  T out;
  std::memcpy(&out, p, sizeof(T));
  return out;
}

struct Backend final : DivaxVideoBackend {
  bool allow_open = true, accept_submit = true;
  std::string calls;
  std::vector<DivaxCommandPair> commands;
  std::vector<uint64_t> addresses;
  std::optional<uint32_t> workload;
  uint32_t width = 0, height = 0, group = 0, start = 0, pitch = 0;
  int32_t flip_index = -1, flip_mode = -1;
  int64_t flip_arg = -1;
  float gamma = 0;
  bool Open(uint32_t w, uint32_t h) override { width = w; height = h; calls += 'O'; return allow_open; }
  void Close() override { calls += 'C'; }
  void RegisterBuffers(uint32_t g, uint32_t s, std::span<const uint64_t> addrs,
                       const DivaxBufferAttr& attr) override {
    group = g; start = s; pitch = attr.pitch_in_pixel;
    addresses.assign(addrs.begin(), addrs.end());
    calls += 'R';
  }
  void UnregisterBuffers(uint32_t g) override { group = g; calls += 'U'; }
  void Flip(int32_t i, int32_t m, int64_t a) override { flip_index = i; flip_mode = m; flip_arg = a; calls += 'F'; }
  void SetGamma(float g) override { gamma = g; }
  bool Submit(std::span<const DivaxCommandPair> c, std::optional<uint32_t> w) override {
    commands.assign(c.begin(), c.end()); workload = w; calls += 'S'; return accept_submit;
  }
  void SubmitDone() override { calls += 'D'; }
};

uint64_t Call(HleWire& wire, const char* nid, std::initializer_list<uint64_t> values,
              const double* fp = nullptr) {
  const auto* binding = wire.Resolve(nid);
  if (!binding) return UINT64_MAX;
  std::array<uint64_t, 14> args{};
  std::copy(values.begin(), values.end(), args.begin());
  return binding->fn(args.data(), values.size(), fp, nullptr);
}
}  // namespace

int main(int argc, char** argv) {
  Backend backend;
  HleWire wire, isolated;
  CHECK(wire.LoadContract(argc > 1 ? argv[1] : "data/contract_divax.tsv"));
  CHECK(RegisterGraphicsDivaxHle(wire, &backend) == 22);
  CHECK(RegisterSystemServiceDivaxHle(wire) == 4);
  CHECK(wire.registered() == 26);
  CHECK(wire.ContractName("uquVH4-Du78") == "sceVideoOutClose");
  CHECK(RegisterGraphicsDivaxHle(isolated) == 22);
  auto call = [&](const char* nid, std::initializer_list<uint64_t> a = {}, const double* fp = nullptr) {
    return Call(wire, nid, a, fp);
  };

  // Port lifecycle and ABI sizes, including deliberately unaligned output buffers.
  CHECK(call("Up36PTk687E", {1, 0, 1, 0}) == Error(0x80290001));
  CHECK(call("Up36PTk687E", {1, 5, 0, 0}) == Error(0x80290001));
  backend.allow_open = false;
  CHECK(call("Up36PTk687E", {1, 0, 0, 0}) == Error(0x80290018));
  backend.allow_open = true;
  CHECK(call("Up36PTk687E", {1, 0, 0, 0}) == 1);
  CHECK(call("Up36PTk687E", {1, 0, 0, 0}) == Error(0x80290009));
  CHECK(backend.width == 1920 && backend.height == 1080);
  CHECK(Call(isolated, "Up36PTk687E", {1, 0, 0, 0}) == 1);
  CHECK(Call(isolated, "b08AgtPlHPg", {}) == 0);
  CHECK(Call(isolated, "uquVH4-Du78", {1}) == 0);
  CHECK(call("b08AgtPlHPg") == 1);
  CHECK(call("U46NwOiJpys", {1, 0, 1, 60}) == Error(0x8029000a));

  std::array<uint8_t, 42> attr;
  attr.fill(0x5a);
  auto* p = attr.data() + 1;
  CHECK(call("i6-sR91Wt-4", {Ptr(p), 0x80000000, 1, 0, 1280, 720, 1344}) == 0);
  CHECK(attr.front() == 0x5a && attr.back() == 0x5a);
  CHECK(Read<uint32_t>(p) == 0x80000000 && Read<uint32_t>(p + 20) == 1344);
  CHECK(Read<uint64_t>(p + 32) == 0 && backend.calls == "OO");
  const uint64_t addresses[] = {0x2000, 0x9000};
  const uint64_t null_address[] = {0};
  CHECK(call("w3BY+tAEiQY", {1, 15, Ptr(addresses), 2, Ptr(p)}) == Error(0x80290001));
  CHECK(call("w3BY+tAEiQY", {1, UINT64_MAX, Ptr(addresses), 2, Ptr(p)}) == Error(0x80290001));
  CHECK(call("w3BY+tAEiQY", {1, 2, Ptr(addresses), UINT64_MAX, Ptr(p)}) == Error(0x80290001));
  CHECK(call("w3BY+tAEiQY", {1, 2, Ptr(null_address), 1, Ptr(p)}) == Error(0x80290002));
  CHECK(call("w3BY+tAEiQY", {1, 2, Ptr(addresses), 2, Ptr(p)}) == 0);
  CHECK(backend.pitch == 1344 && backend.start == 2 && backend.addresses[1] == 0x9000);
  CHECK(call("w3BY+tAEiQY", {1, 3, Ptr(addresses), 1, Ptr(p)}) == Error(0x80290010));
  CHECK(call("w3BY+tAEiQY", {1, 6, Ptr(addresses), 1, Ptr(p)}) == 1);
  CHECK(backend.group == 1 && backend.start == 6);
  CHECK(call("N5KDtkIjjJ4", {1, 1}) == 0);
  CHECK(call("N5KDtkIjjJ4", {1, 1}) == Error(0x80290001));
  CHECK(call("U46NwOiJpys", {1, 6, 1, 61}) == Error(0x8029000a));
  CHECK(call("U46NwOiJpys", {1, 3, 1, 62}) == 0);
  CHECK(backend.flip_index == 3 && backend.flip_arg == 62);
  CHECK(call("zgXifHT9ErY", {1}) == 0);
  CHECK(call("CBiu4mCE1DA", {1, 0}) == 0);

  std::array<uint8_t, 50> resolution;
  resolution.fill(0x5a);
  CHECK(call("6kPnj51T62Y", {1, Ptr(resolution.data() + 1)}) == 0);
  CHECK(Read<int32_t>(resolution.data() + 1) == 1920 && Read<uint64_t>(resolution.data() + 17) == 3);
  CHECK(resolution.front() == 0x5a && resolution[48] == 0 && resolution.back() == 0x5a);
  CHECK(call("Xru92wHJRmg", {5, 1, 0}) == Error(0x8029000c));
  CHECK(call("oNOQn3knW6s", {5, 1}) == Error(0x8029000c));

  float gamma = 0;
  double xmm = std::bit_cast<double>(uint64_t(std::bit_cast<uint32_t>(1.25f)));
  CHECK(call("DYhhWbJSeRg", {Ptr(&gamma), UINT64_MAX}, &xmm) == 0 && gamma == 1.25f);
  CHECK(call("pv9CI5VC+R0", {1, Ptr(&gamma)}) == 0 && backend.gamma == 1.25f);
  xmm = std::bit_cast<double>(uint64_t(std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN())));
  CHECK(call("DYhhWbJSeRg", {Ptr(&gamma)}, &xmm) == Error(0x80290001) && gamma == 1.25f);
  std::array<uint8_t, 32> mode{};
  CHECK(call("pjkDsgxli6c", {Ptr(mode.data()), 3}) == 0 && mode[0] == 0);
  CHECK(call("pjkDsgxli6c", {Ptr(mode.data()), 32}) == 0);
  CHECK(Read<uint32_t>(mode.data()) == 32 && mode[4] == 0xff && mode.back() == 0xff);
  CHECK(call("N1bEoJ4SRw4", {1, 0, Ptr(mode.data()), 0, 32, 0}) == 0);
  mode[6] = 12;
  CHECK(call("N1bEoJ4SRw4", {1, 0, Ptr(mode.data()), 0, 32, 0}) == Error(0x80290016));

  // Gnm requests: do not touch PM4 memory, preserve both arrays, stack args and order.
  constexpr uint64_t draw[] = {0x4000, 0x8000}, constant[] = {0x5000, 0};
  constexpr uint32_t ds[] = {16, 8}, cs[] = {4, 0}, bad_ds[] = {16, 7};
  CHECK(Call(isolated, "zwY0YV91TTI", {1, Ptr(draw), Ptr(ds), 0, 0}) == Error(0x80d110ff));
  CHECK(call("zwY0YV91TTI", {2, Ptr(draw), Ptr(ds), Ptr(constant), Ptr(cs)}) == 0);
  CHECK(backend.commands.size() == 2 && !backend.workload);
  CHECK(backend.commands[0].draw_address == 0x4000 && backend.commands[0].draw_dwords == 4);
  CHECK(backend.commands[0].constant_address == 0x5000 && backend.commands[0].constant_dwords == 1);
  CHECK(backend.commands[1].constant_address == 0 && backend.commands[1].constant_dwords == 0);
  CHECK(call("jRcI8VcgTz4", {19, 1, Ptr(draw), Ptr(ds), 0, 0}) == 0 && backend.workload == 19);
  backend.calls.clear();
  CHECK(call("zwY0YV91TTI", {2, Ptr(draw), Ptr(bad_ds), 0, 0}) == Error(0x80d11000));
  CHECK(call("zwY0YV91TTI", {65, Ptr(draw), Ptr(ds), 0, 0}) == Error(0x80d11000));
  CHECK(call("zwY0YV91TTI", {1, Ptr(draw), Ptr(ds), 0, Ptr(cs)}) == Error(0x80d11000));
  CHECK(call("xbxNatawohc", {1, Ptr(draw), Ptr(ds), 0, 0, 1, 4, 1, 72}) == Error(0x80d11082));
  CHECK(call("xbxNatawohc", {1, Ptr(draw), Ptr(ds), 0, 0, 1}) == Error(0x80d11000));
  CHECK(backend.calls.empty());
  backend.accept_submit = false;
  CHECK(call("xbxNatawohc", {1, Ptr(draw), Ptr(ds), 0, 0, 1, 3, 1, 72}) == Error(0x80d110ff));
  CHECK(backend.calls == "S" && backend.flip_arg == 62);
  backend.accept_submit = true;
  CHECK(call("xbxNatawohc", {1, Ptr(draw), Ptr(ds), 0, 0, 1, 3, 1, 72}) == 0);
  CHECK(backend.calls == "SSF" && backend.flip_arg == 72 && !backend.workload);
  CHECK(call("Ga6r7H6Y0RI", {25, 1, Ptr(draw), Ptr(ds), 0, 0, 1, 2, 1, UINT64_MAX - 1}) == 0);
  CHECK(backend.calls == "SSFSF" && backend.flip_index == 2 && backend.flip_mode == 1 &&
        backend.flip_arg == -2 && backend.workload == 25);
  CHECK(call("yvZ73uQUqrk") == 0 && backend.calls.back() == 'D');
  std::array<uint8_t, 64> flip_status{};
  CHECK(call("SbU3dwp80lQ", {1, Ptr(flip_status.data())}) == 0);
  CHECK(Read<uint64_t>(flip_status.data()) == 3 && Read<int64_t>(flip_status.data() + 24) == -2);
  CHECK(Read<int32_t>(flip_status.data() + 56) == 2);
  CHECK(call("uquVH4-Du78", {1}) == 0 && backend.calls.back() == 'C');
  CHECK(call("U46NwOiJpys", {1, 3, 1, 1}) == Error(0x8029000b));
  CHECK(call("Up36PTk687E", {1, 0, 0, 0}) == 1);
  CHECK(call("U46NwOiJpys", {1, 3, 1, 1}) == Error(0x8029000a));
  CHECK(call("uquVH4-Du78", {1}) == 0);

  // SystemService touches only known status fields and copies a bounded full event.
  CHECK(call("Vo5V8KAwCmk") == 0);
  float ratio = 0;
  CHECK(call("1n37q1Bvc5Y", {Ptr(&ratio)}) == 0 && ratio == 1.0f);
  CHECK(call("1n37q1Bvc5Y", {0}) == Error(0x80a10003));
  std::array<uint8_t, 10> status;
  status.fill(0x5a);
  std::array<uint8_t, 8197> event;
  event.fill(0x5a);
  const std::array<uint8_t, 8193> payload = [] { std::array<uint8_t, 8193> p; p.fill(42); return p; }();
  CHECK(call("656LMQSrg6U", {Ptr(event.data())}) == Error(0x80a10004) && event[0] == 0x5a);
  DivaxPushSystemServiceEvent(0x10000006, payload.data(), payload.size());
  DivaxPushSystemServiceEvent(0x10000007, nullptr, 0);
  CHECK(call("rPo6tV8D9bM", {Ptr(status.data())}) == 0);
  CHECK(Read<int32_t>(status.data()) == 2 && status[6] == 1 && status.back() == 0x5a);
  CHECK(call("656LMQSrg6U", {Ptr(event.data())}) == 0);
  CHECK(Read<int32_t>(event.data()) == 0x10000006 && event[8195] == 42 && event.back() == 0x5a);
  CHECK(call("656LMQSrg6U", {Ptr(event.data())}) == 0);
  CHECK(Read<int32_t>(event.data()) == 0x10000007 && event[4] == 0 && event[8195] == 0);
  CHECK(call("656LMQSrg6U", {Ptr(event.data())}) == Error(0x80a10004));

  std::printf("\n结果: %s (%d 失败)\n", failures ? "FAILED" : "ALL PASS", failures);
  return failures ? 1 : 0;
}
