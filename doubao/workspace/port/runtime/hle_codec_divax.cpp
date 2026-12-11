// divax-port — 图像编解码 HLE（DIVA X / CUSA02908，28 个导入）
//
// 覆盖：libSceVideodec2 (10) + PngDec (5) + PngEnc (4) + JpegDec (5) + JpegEnc (4)
//
// 现状：**头解析真、解码假**。
//   - PNG/JPEG 的 ParseHeader 是真解析：读 IHDR / SOFn 得到宽高、位深、通道数，
//     游戏据此分配纹理/布局是可靠的。
//   - Decode/Encode 返回"不支持"：没有接 libpng/libjpeg，也没有 ATRAC9 之外的
//     视频解码器（Videodec2 走的是 GPU 硬解路径，需要 Gnm 后端）。
//   - Videodec2 的句柄/内存查询/队列分配是结构实现，帧数据不会产出。
//
// 因此 DIVA X 的 MV 播放会失败但不会崩；静态贴图（若走 PngDec 解码）会显示占位。
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_codec_divax.h"

#include "divaft/hle_common.h"

#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace divaft {
namespace {

// 统一的"未实现"返回：各库的具体错误码未能从公开资料核实，游戏侧只判断非 0。
constexpr int32_t kNotSupported = static_cast<int32_t>(0x80000000);
constexpr int32_t kOk = 0;
constexpr int32_t kInvalidArg = static_cast<int32_t>(0x80000001);

struct Decoder {
  uint32_t codec = 0;  // 0=png 1=jpeg 2=videodec
  uint32_t width = 0, height = 0, channels = 0, bit_depth = 0;
};

std::mutex g_mu;
std::unordered_map<int32_t, Decoder> g_decoders;
int32_t g_next = 0x100;

// PNG：8 字节签名 + IHDR（宽@16 高@20，位深@24，颜色类型@25）
bool ParsePng(const uint8_t* p, size_t n, Decoder* out) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (n < 33 || std::memcmp(p, sig, 8) != 0) return false;
  if (std::memcmp(p + 12, "IHDR", 4) != 0) return false;
  auto be32 = [](const uint8_t* q) {
    return (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) | q[3];
  };
  out->width = be32(p + 16);
  out->height = be32(p + 20);
  out->bit_depth = p[24];
  const uint8_t color_type = p[25];
  out->channels = color_type == 0 ? 1 : color_type == 2 ? 3 : color_type == 3 ? 1
                  : color_type == 4 ? 2 : 4;
  return out->width && out->height;
}

// JPEG：SOI 后逐段扫描，找 SOF0..SOF3/5..7/9..11/13..15（高@+5 宽@+7，通道@+9）
bool ParseJpeg(const uint8_t* p, size_t n, Decoder* out) {
  if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return false;
  size_t i = 2;
  while (i + 4 <= n) {
    if (p[i] != 0xFF) {
      ++i;
      continue;
    }
    const uint8_t marker = p[i + 1];
    if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
      i += 2;
      continue;
    }
    const size_t len = (size_t(p[i + 2]) << 8) | p[i + 3];
    const bool is_sof = (marker >= 0xC0 && marker <= 0xC3) || (marker >= 0xC5 && marker <= 0xC7) ||
                        (marker >= 0xC9 && marker <= 0xCB) || (marker >= 0xCD && marker <= 0xCF);
    if (is_sof) {
      if (i + 9 >= n) return false;
      out->bit_depth = p[i + 4];
      out->height = (uint32_t(p[i + 5]) << 8) | p[i + 6];
      out->width = (uint32_t(p[i + 7]) << 8) | p[i + 8];
      out->channels = p[i + 9];
      return out->width && out->height;
    }
    if (marker == 0xDA) break;  // 进入扫描数据
    i += 2 + len;
  }
  return false;
}

}  // namespace

size_t RegisterCodecDivaxHle(HleWire& wire) {
  size_t n = 0;
  auto vd = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceVideodec2", name, std::move(fn));
    ++n;
  };
  auto pd = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libScePngDec", name, std::move(fn));
    ++n;
  };
  auto pe = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libScePngEnc", name, std::move(fn));
    ++n;
  };
  auto jd = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceJpegDec", name, std::move(fn));
    ++n;
  };
  auto je = [&](const char* nid, const char* name, HleFn fn) {
    wire.Register(nid, "libSceJpegEnc", name, std::move(fn));
    ++n;
  };

  // ── libSceVideodec2（GPU 硬解，需要 Gnm 后端）─────────────────────────────
  vd("CNNRoRYd8XI", "sceVideodec2CreateDecoder", [](const uint64_t* a, unsigned) -> uint64_t {
    // (const SceVideodec2DecoderParameters* p, SceVideodec2DecoderHandle* out)
    if (!a[1]) return Error(kInvalidArg);
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t h = ++g_next;
    g_decoders[h] = {2, 0, 0, 0, 0};
    Store<int32_t>(a[1], h);
    return Error(kOk);
  });
  vd("jwImxXRGSKA", "sceVideodec2DeleteDecoder", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_decoders.erase(AsI32(a[0])) ? Error(kOk) : Error(kInvalidArg);
  });
  vd("852F5+q6+iM", "sceVideodec2Decode", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kNotSupported);  // 无 GPU 解码后端
  });
  vd("l1hXwscLuCY", "sceVideodec2Flush", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  vd("wJXikG6QFN8", "sceVideodec2Reset", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  vd("NtXRa3dRzU0", "sceVideodec2GetPictureInfo", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) ZeroBytes(a[1], 0x80);
    return Error(kNotSupported);
  });
  vd("qqMCwlULR+E", "sceVideodec2QueryDecoderMemoryInfo",
     [](const uint64_t* a, unsigned) -> uint64_t {
       // (const params*, SceVideodec2MemoryInfo* out)：按 1080p 粗估 8MB
       if (a[1]) {
         ZeroBytes(a[1], 0x20);
         Store<uint64_t>(a[1] + 0x00, 8u << 20);
       }
       return Error(kOk);
     });
  vd("RnDibcGCPKw", "sceVideodec2QueryComputeMemoryInfo",
     [](const uint64_t* a, unsigned) -> uint64_t {
       if (a[1]) {
         ZeroBytes(a[1], 0x20);
         Store<uint64_t>(a[1] + 0x00, 1u << 20);
       }
       return Error(kOk);
     });
  vd("eD+X2SmxUt4", "sceVideodec2AllocateComputeQueue",
     [](const uint64_t* a, unsigned) -> uint64_t {
       static int32_t queue = 1;
       if (a[0]) Store<uint64_t>(a[0], reinterpret_cast<uint64_t>(&queue));
       return Error(kOk);
     });
  vd("UvtA3FAiF4Y", "sceVideodec2ReleaseComputeQueue",
     [](const uint64_t*, unsigned) -> uint64_t { return Error(kOk); });

  // ── libScePngDec：头解析真、解码假 ────────────────────────────────────────
  pd("m0uW+8pFyaw", "scePngDecCreate", [](const uint64_t* a, unsigned) -> uint64_t {
    // (const ScePngDecCreateParam* p, ScePngDecLibrary* out)
    if (!a[1]) return Error(kInvalidArg);
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t h = ++g_next;
    g_decoders[h] = {0, 0, 0, 0, 0};
    Store<int32_t>(a[1], h);
    return Error(kOk);
  });
  pd("QbD+eENEwo8", "scePngDecDelete", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_decoders.erase(AsI32(a[0]));
    return Error(kOk);
  });
  pd("U6h4e5JRPaQ", "scePngDecParseHeader", [](const uint64_t* a, unsigned) -> uint64_t {
    // (handle, const void* data, size_t size, ScePngDecInfo* out)
    Decoder d{0};
    if (!ParsePng(reinterpret_cast<const uint8_t*>(a[1]), static_cast<size_t>(a[2]), &d))
      return Error(kInvalidArg);
    if (a[3]) {
      ZeroBytes(a[3], 0x40);
      Store<uint32_t>(a[3] + 0x00, d.width);
      Store<uint32_t>(a[3] + 0x04, d.height);
      Store<uint8_t>(a[3] + 0x08, static_cast<uint8_t>(d.bit_depth));
      Store<uint8_t>(a[3] + 0x09, static_cast<uint8_t>(d.channels));
    }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_decoders.find(AsI32(a[0]));
    if (it != g_decoders.end()) it->second = d;
    return Error(kOk);
  });
  pd("WC216DD3El4", "scePngDecDecode", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kNotSupported);  // 未接 libpng
  });

  // ── libScePngEnc ─────────────────────────────────────────────────────────
  pe("7aGTPfrqT9s", "scePngEncCreate", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[1]) return Error(kInvalidArg);
    static int32_t handle = 1;
    Store<int32_t>(a[1], handle);
    return Error(kOk);
  });
  pe("RUrWdwTWZy8", "scePngEncDelete", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  pe("xgDjJKpcyHo", "scePngEncEncode", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kNotSupported);
  });
  pe("9030RnBDoh4", "scePngEncQueryMemorySize", [](const uint64_t* a, unsigned) -> uint64_t {
    if (a[1]) Store<uint32_t>(a[1], 4u << 20);
    return Error(kOk);
  });

  // ── libSceJpegDec ────────────────────────────────────────────────────────
  jd("JPh3Zgg0Zwc", "sceJpegDecCreate", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[1]) return Error(kInvalidArg);
    std::lock_guard<std::mutex> lk(g_mu);
    const int32_t h = ++g_next;
    g_decoders[h] = {1, 0, 0, 0, 0};
    Store<int32_t>(a[1], h);
    return Error(kOk);
  });
  jd("Hwh11+m5KoI", "sceJpegDecDelete", [](const uint64_t* a, unsigned) -> uint64_t {
    std::lock_guard<std::mutex> lk(g_mu);
    g_decoders.erase(AsI32(a[0]));
    return Error(kOk);
  });
  jd("LSinoSQH790", "sceJpegDecParseHeader", [](const uint64_t* a, unsigned) -> uint64_t {
    Decoder d{1};
    if (!ParseJpeg(reinterpret_cast<const uint8_t*>(a[1]), static_cast<size_t>(a[2]), &d))
      return Error(kInvalidArg);
    if (a[3]) {
      ZeroBytes(a[3], 0x40);
      Store<uint32_t>(a[3] + 0x00, d.width);
      Store<uint32_t>(a[3] + 0x04, d.height);
      Store<uint8_t>(a[3] + 0x08, static_cast<uint8_t>(d.channels));
    }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_decoders.find(AsI32(a[0]));
    if (it != g_decoders.end()) it->second = d;
    return Error(kOk);
  });
  jd("1kzQRoWEgSA", "sceJpegDecDecode", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kNotSupported);  // 未接 libjpeg
  });
  jd("uNAUmANZMEw", "sceJpegDecQueryMemorySize", [](const uint64_t*, unsigned) -> uint64_t {
    return 4u << 20;
  });

  // ── libSceJpegEnc ────────────────────────────────────────────────────────
  je("K+rocojkr-I", "sceJpegEncCreate", [](const uint64_t* a, unsigned) -> uint64_t {
    if (!a[1]) return Error(kInvalidArg);
    static int32_t handle = 1;
    Store<int32_t>(a[1], handle);
    return Error(kOk);
  });
  je("j1LyMdaM+C0", "sceJpegEncDelete", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kOk);
  });
  je("QbrU0cUghEM", "sceJpegEncEncode", [](const uint64_t*, unsigned) -> uint64_t {
    return Error(kNotSupported);
  });
  je("o6ZgXfFdWXQ", "sceJpegEncQueryMemorySize", [](const uint64_t*, unsigned) -> uint64_t {
    return 4u << 20;
  });

  return n;
}

// ── 诊断 ────────────────────────────────────────────────────────────────────
size_t DivaxCodecDecoderCount() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_decoders.size();
}

bool DivaxCodecParseHeader(const void* data, size_t size, bool png, DivaxImageInfo* out) {
  Decoder d{};
  const auto* p = static_cast<const uint8_t*>(data);
  const bool ok = png ? ParsePng(p, size, &d) : ParseJpeg(p, size, &d);
  if (ok && out) *out = {d.width, d.height, d.channels, d.bit_depth};
  return ok;
}

void DivaxCodecReset() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_decoders.clear();
}

}  // namespace divaft
