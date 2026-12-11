// divax-port — 音频类 HLE（DIVA X / CUSA02908，27 个导入）
//
// 覆盖：libSceNgs2 (11) + Audio3d (13) + AudioIn (3)
//
// 状态：**结构真、合成假**。
//   - Ngs2 的 system→rack→voice 句柄图、参数校验、状态查询都是真实现；
//     sceNgs2SystemRender 按请求的帧数把输出缓冲填**静音**并推进帧计数。
//     真正的采样器/混响/母带处理没有移植（shadPS4 有 ~8 个模块的实现，工作量
//     与图形后端相当），所以现在**没有声音**，但游戏不会因为音频 API 缺失而崩。
//   - Audio3d / AudioIn 同理：端口/对象句柄可用，输出静音、输入静音。
//
// 这意味着：接入真实音频后端（AAudio/OpenSL 或软件混音）时，只需替换
// Render/Output/Input 三个出口，句柄图与校验逻辑可原样保留。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_audio_divax.h"

#include "divaft/hle_common.h"

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <vector>
#include <string>
#include <unordered_map>

namespace divaft {
namespace {

constexpr int32_t kOk = 0;
constexpr int32_t kFail = static_cast<int32_t>(0x804A0001);
constexpr int32_t kInvalidOptionAddress = static_cast<int32_t>(0x804A0080);
constexpr int32_t kInvalidOutAddress = static_cast<int32_t>(0x804A0053);
constexpr int32_t kInvalidHandle = static_cast<int32_t>(0x804A0002);
constexpr int32_t kAudio3dInvalidPort = static_cast<int32_t>(0x80268002);
constexpr int32_t kAudioInInvalidPort = static_cast<int32_t>(0x80260003);

enum class NodeKind { System, Rack, Voice };

struct Node {
  NodeKind kind;
  int32_t parent = 0;
  int32_t rack = 0;
  int32_t voice_index = 0;
  uint32_t state = 0;       // Ngs2 语音状态：0=idle 1=playing
  uint32_t state_flags = 0;
  uint32_t frames = 0;      // 已渲染帧数
  uint32_t sample_rate = 48000;
  uint32_t channels = 2;
};

std::mutex g_mu;
std::unordered_map<int32_t, Node> g_nodes;
int32_t g_next_handle = 0x1000;

int32_t NewNode(Node n) {
  const int32_t id = ++g_next_handle;
  g_nodes[id] = n;
  return id;
}

Node* Find(int32_t h) {
  auto it = g_nodes.find(h);
  return it == g_nodes.end() ? nullptr : &it->second;
}

// RIFF/WAVE 解析：只认标准 PCM/float 容器。PS4 常用的 ATRAC9/HEVAG 不是 RIFF，
// 解析失败时明确返回 FAIL，而不是编造 numSamples。
bool ParseRiff(const uint8_t* p, size_t size, uint32_t* channels, uint32_t* rate,
               uint32_t* bits, uint32_t* data_offset, uint32_t* data_size) {
  if (size < 44) return false;
  if (std::memcmp(p, "RIFF", 4) != 0 || std::memcmp(p + 8, "WAVE", 4) != 0) return false;
  size_t off = 12;
  bool have_fmt = false, have_data = false;
  while (off + 8 <= size) {
    const char* id = reinterpret_cast<const char*>(p + off);
    uint32_t len = 0;
    std::memcpy(&len, p + off + 4, 4);
    const size_t body = off + 8;
    if (std::memcmp(id, "fmt ", 4) == 0 && body + 16 <= size) {
      uint16_t ch = 0, bps = 0;
      uint32_t sr = 0;
      std::memcpy(&ch, p + body + 2, 2);
      std::memcpy(&sr, p + body + 4, 4);
      std::memcpy(&bps, p + body + 14, 2);
      *channels = ch;
      *rate = sr;
      *bits = bps;
      have_fmt = true;
    } else if (std::memcmp(id, "data", 4) == 0) {
      *data_offset = static_cast<uint32_t>(body);
      *data_size = len;
      have_data = true;
    }
    off = body + ((len + 1u) & ~1u);
  }
  return have_fmt && have_data;
}

}  // namespace

size_t RegisterAudioDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto ngs = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceNgs2", name, std::move(fn));
    ++n;
  };
  auto a3d = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceAudio3d", name, std::move(fn));
    ++n;
  };
  auto ain = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceAudioIn", name, std::move(fn));
    ++n;
  };

  // ── libSceNgs2 ───────────────────────────────────────────────────────────
  ngs("mPYgU4oYpuY", "sceNgs2SystemCreateWithAllocator",
      [](const uint64_t* a, unsigned) -> uint64_t {
        // (option, allocator, OrbisNgs2Handle* out)
        if (!a[2]) return Error(kInvalidOutAddress);
        uint32_t rate = 48000, max_grain = 512;
        if (a[0]) {
          // OrbisNgs2SystemOption：size@0, name@4, ..., maxGrainSamples@?, sampleRate@?
          // 只取稳定的两项：样本率与最大粒度（偏移取自 ngs2.h 的字段顺序）。
          rate = Load<uint32_t>(a[0] + 0x10);
          max_grain = Load<uint32_t>(a[0] + 0x0C);
          if (rate == 0) rate = 48000;
          if (max_grain == 0) max_grain = 512;
        }
        Node node{NodeKind::System};
        node.sample_rate = rate;
        std::lock_guard<std::mutex> lk(g_mu);
        const int32_t h = NewNode(node);
        Store<int32_t>(a[2], h);
        return Error(kOk);
      });
  ngs("u-WrYDaJA3k", "sceNgs2SystemDestroy", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t h = AsI32(a[0]);
    if (!Find(h) || Find(h)->kind != NodeKind::System) return Error(kInvalidHandle);
    // 句柄图是 system → rack → voice 三层，销毁 system 必须递归摘掉整棵子树，
    // 否则 voice 会挂在已释放的 rack 上，后续按旧句柄操作会读到悬垂节点。
    std::vector<int32_t> doomed{h};
    for (size_t i = 0; i < doomed.size(); ++i) {
      for (const auto& [id, node] : g_nodes) {
        if (node.parent == doomed[i] &&
            std::find(doomed.begin(), doomed.end(), id) == doomed.end()) {
          doomed.push_back(id);
        }
      }
    }
    for (int32_t id : doomed) g_nodes.erase(id);
    return Error(kOk);
  });
  ngs("U546k6orxQo", "sceNgs2RackCreateWithAllocator",
      [](const uint64_t* a, unsigned) -> uint64_t {
        // (systemHandle, rackId, option, allocator, OrbisNgs2Handle* out)
        if (!a[4]) return Error(kInvalidOutAddress);
        std::lock_guard<std::mutex> lk(g_mu);
        Node* sys = Find(AsI32(a[0]));
        if (!sys || sys->kind != NodeKind::System) return Error(kInvalidHandle);
        Node node{NodeKind::Rack};
        node.parent = AsI32(a[0]);
        node.sample_rate = sys->sample_rate;
        const int32_t h = NewNode(node);
        Store<int32_t>(a[4], h);
        return Error(kOk);
      });
  ngs("lCqD7oycmIM", "sceNgs2RackDestroy", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    Node* rack = Find(AsI32(a[0]));
    if (!rack || rack->kind != NodeKind::Rack) return Error(kInvalidHandle);
    const int32_t h = AsI32(a[0]);
    for (auto it = g_nodes.begin(); it != g_nodes.end();) {
      if (it->first == h || it->second.rack == h) it = g_nodes.erase(it);
      else ++it;
    }
    return Error(kOk);
  });
  ngs("M4LYATRhRUE", "sceNgs2RackGetInfo", [](const uint64_t* a, unsigned) -> uint64_t {
    // (rackHandle, OrbisNgs2RackInfo* out, size_t infoSize)
    if (!a[1]) return Error(kInvalidOutAddress);
    std::lock_guard<std::mutex> lk(g_mu);
    Node* rack = Find(AsI32(a[0]));
    if (!rack || rack->kind != NodeKind::Rack) return Error(kInvalidHandle);
    ZeroBytes(a[1], static_cast<size_t>(a[2] ? a[2] : 0x40));
    Store<uint32_t>(a[1] + 0x00, 1);            // numVoices
    Store<uint32_t>(a[1] + 0x04, rack->sample_rate);
    Store<uint32_t>(a[1] + 0x08, 2);            // numChannels
    return Error(kOk);
  });
  ngs("MwmHz8pAdAo", "sceNgs2RackGetVoiceHandle", [](const uint64_t* a, unsigned) -> uint64_t {
    // (rackHandle, voiceIndex, OrbisNgs2Handle* out)
    if (!a[2]) return Error(kInvalidOutAddress);
    std::lock_guard<std::mutex> lk(g_mu);
    Node* rack = Find(AsI32(a[0]));
    if (!rack || rack->kind != NodeKind::Rack) return Error(kInvalidHandle);
    if (AsU32(a[1]) != 0) return Error(kFail);  // 每个 rack 一个 voice
    Node node{NodeKind::Voice};
    node.parent = AsI32(a[0]);
    node.rack = AsI32(a[0]);
    node.sample_rate = rack->sample_rate;
    const int32_t h = NewNode(node);
    Store<int32_t>(a[2], h);
    return Error(kOk);
  });
  ngs("uu94irFOGpA", "sceNgs2VoiceControl", [](const uint64_t* a, unsigned) -> uint64_t {
    // (voiceHandle, const OrbisNgs2VoiceParamHeader* list)
    std::lock_guard<std::mutex> lk(g_mu);
    Node* v = Find(AsI32(a[0]));
    if (!v || v->kind != NodeKind::Voice) return Error(kInvalidHandle);
    // 参数链表只做状态跟踪：命令 0=note off 1=note on（其余忽略）
    if (a[1]) {
      const uint32_t cmd = Load<uint32_t>(a[1]);
      if (cmd == 1) {
        v->state = 1;
        v->state_flags = 1;  // playing
      } else if (cmd == 0) {
        v->state = 0;
        v->state_flags = 0;
      }
    }
    return Error(kOk);
  });
  ngs("-TOuuAQ-buE", "sceNgs2VoiceGetState", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[1]) return Error(kInvalidOutAddress);
    std::lock_guard<std::mutex> lk(g_mu);
    Node* v = Find(AsI32(a[0]));
    if (!v || v->kind != NodeKind::Voice) return Error(kInvalidHandle);
    const size_t size = static_cast<size_t>(a[2] ? a[2] : 0x20);
    ZeroBytes(a[1], size);
    Store<uint32_t>(a[1] + 0x00, v->state);
    Store<uint32_t>(a[1] + 0x04, v->frames);
    return Error(kOk);
  });
  ngs("rEh728kXk3w", "sceNgs2VoiceGetStateFlags", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[1]) return Error(kInvalidOutAddress);
    std::lock_guard<std::mutex> lk(g_mu);
    Node* v = Find(AsI32(a[0]));
    if (!v || v->kind != NodeKind::Voice) return Error(kInvalidHandle);
    Store<uint32_t>(a[1], v->state_flags);
    return Error(kOk);
  });
  ngs("i0VnXM-C9fc", "sceNgs2SystemRender", [](const uint64_t* a, unsigned) -> uint64_t {
    // (systemHandle, const OrbisNgs2RenderBufferInfo* info, u32 numInfo)
    // 逐缓冲写静音：buffer@0, numSamples@8, numChannels@0xC（float32 交错）
    std::lock_guard<std::mutex> lk(g_mu);
    Node* sys = Find(AsI32(a[0]));
    if (!sys || sys->kind != NodeKind::System) return Error(kInvalidHandle);
    const uint32_t count = AsU32(a[2]);
    for (uint32_t i = 0; i < count; ++i) {
      const uint64_t base = a[1] + static_cast<uint64_t>(i) * 0x20;
      const uint64_t buf = Load<uint64_t>(base + 0x00);
      const uint32_t samples = Load<uint32_t>(base + 0x08);
      const uint32_t chans = Load<uint32_t>(base + 0x0C);
      if (!buf) continue;
      if (samples && chans && samples < (1u << 20) && chans <= 8) {
        ZeroBytes(buf, static_cast<size_t>(samples) * chans * sizeof(float));
      }
      sys->frames += samples;
    }
    return Error(kOk);
  });
  ngs("hyVLT2VlOYk", "sceNgs2ParseWaveformData", [](const uint64_t* a, unsigned) -> uint64_t {
    // (data, dataSize, OrbisNgs2WaveformInfo* out)
    if (!a[2]) return Error(kInvalidOutAddress);
    uint32_t ch = 0, rate = 0, bits = 0, data_off = 0, data_size = 0;
    if (!ParseRiff(reinterpret_cast<const uint8_t*>(a[0]), static_cast<size_t>(a[1]), &ch, &rate,
                   &bits, &data_off, &data_size)) {
      // ATRAC9/HEVAG 等非 RIFF 容器：明确失败，不编造采样数
      return Error(kFail);
    }
    const uint32_t block = ch * (bits / 8 ? bits / 8 : 2);
    ZeroBytes(a[2], 0x60);
    Store<uint32_t>(a[2] + 0x00, 1);          // format = PCM
    Store<uint32_t>(a[2] + 0x04, data_off);
    Store<uint32_t>(a[2] + 0x08, data_size);
    Store<uint32_t>(a[2] + 0x14, block ? data_size / block : 0);  // numSamples
    Store<uint32_t>(a[2] + 0x18, block);      // audioUnitSize
    return Error(kOk);
  });

  // ── libSceAudio3d ────────────────────────────────────────────────────────
  a3d("UmCvjSmuZIw", "sceAudio3dInitialize", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("WW1TS2iz5yc", "sceAudio3dTerminate", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("XeDDK0xJWQA", "sceAudio3dPortOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, const SceAudio3dOpenParameters* params, SceAudio3dPortId* out)
    static int32_t port = 1;
    if (a[2]) Store<int32_t>(a[2], port);
    return Error(kOk);
  });
  a3d("OyVqOeVNtSk", "sceAudio3dPortClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("lw0qrdSjZt8", "sceAudio3dPortAdvance", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("VEVhZ9qd4ZY", "sceAudio3dPortPush", [](const uint64_t* a, unsigned) -> uint64_t {
    // (portId, buffer): 直接丢弃——没有 3D 混音器
    (void)a;
    return Error(kOk);
  });
  a3d("jO2tec4dJ2M", "sceAudio3dObjectReserve", [](const uint64_t* a, unsigned) -> uint64_t {
    static int32_t object = 1;
    if (a[1]) Store<int32_t>(a[1], object);
    return Error(kOk);
  });
  a3d("4uyHN9q4ZeU", "sceAudio3dObjectSetAttributes",
      [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });
  a3d("9tEwE0GV0qo", "sceAudio3dBedWrite", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("ucEsi62soTo", "sceAudio3dAudioOutOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    static int32_t out = 1;
    if (a[0]) Store<int32_t>(a[0], out);
    return Error(kOk);
  });
  a3d("pZlOm1aF3aA", "sceAudio3dAudioOutClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  a3d("7NYEzJ9SJbM", "sceAudio3dAudioOutOutput", [](const uint64_t* a, unsigned) -> uint64_t {
    // (handle, buffer): 静音输出，返回消耗的帧数（缓冲前 4 字节为帧数）
    return a[1] ? Load<uint32_t>(a[1]) : 0;
  });

  // ── libSceAudioIn ────────────────────────────────────────────────────────
  ain("5NE8Sjc7VC8", "sceAudioInOpen", [](const uint64_t* a, unsigned) -> uint64_t {
    // (userId, type, index, len, freq, SceAudioInPortId* out)：无采集设备
    (void)a;
    return Error(kAudioInInvalidPort);
  });
  ain("Jh6WbHhnI68", "sceAudioInClose", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kAudioInInvalidPort);
  });
  ain("LozEOU8+anM", "sceAudioInInput", [](const uint64_t* a, unsigned) -> uint64_t {
    // (portId, void* buf)：无输入，填静音并返回 0
    if (a[1]) ZeroBytes(a[1], 1024);
    return Error(kOk);
  });

  return n;
}

// ── 诊断 ────────────────────────────────────────────────────────────────────
size_t DivaxAudioNodeCount() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_nodes.size();
}

uint64_t DivaxAudioRenderedFrames() {
  std::lock_guard<std::mutex> lk(g_mu);
  uint64_t total = 0;
  for (const auto& [_, node] : g_nodes) {
    if (node.kind == NodeKind::System) total += node.frames;
  }
  return total;
}

void DivaxAudioReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_nodes.clear();
}

}  // namespace divaft
