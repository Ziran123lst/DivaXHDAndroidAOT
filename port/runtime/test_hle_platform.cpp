// 平台类 HLE 单元测试：存档 / NP / 音频 / 编解码 / UI / VR / 未知导入
// SPDX-License-Identifier: GPL-2.0-or-later
#include "divaft/hle_audio_divax.h"
#include "divaft/hle_codec_divax.h"
#include "divaft/hle_fios_divax.h"
#include "divaft/hle_np_divax.h"
#include "divaft/hle_storage_divax.h"
#include "divaft/hle_stub.h"
#include "divaft/hle_ui_divax.h"
#include "divaft/hle_unknown_divax.h"
#include "divaft/hle_vr_divax.h"
#include "test_harness.h"

#include <sys/stat.h>
#include <unistd.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace divax_test;

namespace {

struct SaveDataMount2 {
  int32_t user_id;
  int32_t pad;
  uint64_t dir_name;
  uint64_t blocks;
  uint32_t mount_mode;
  uint8_t reserved[32];
  int32_t pad2;
};
static_assert(sizeof(SaveDataMount2) == 0x40, "Mount2 必须是 0x40 字节");

std::string MakeTempDir() {
  char tmpl[] = "/tmp/divax-plat-XXXXXX";
  const char* d = ::mkdtemp(tmpl);
  return d ? std::string(d) : std::string();
}

// 生成一个 16bit 单声道 8kHz 的最小 WAV（16 个采样）
std::vector<uint8_t> MakeWav() {
  std::vector<uint8_t> w;
  auto put32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) w.push_back(static_cast<uint8_t>(v >> (8 * i)));
  };
  auto put16 = [&](uint16_t v) {
    w.push_back(static_cast<uint8_t>(v));
    w.push_back(static_cast<uint8_t>(v >> 8));
  };
  const uint32_t data_size = 32;
  w.insert(w.end(), {'R', 'I', 'F', 'F'});
  put32(36 + data_size);
  w.insert(w.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
  put32(16);
  put16(1);            // PCM
  put16(1);            // 单声道
  put32(8000);         // 采样率
  put32(16000);        // byte rate
  put16(2);            // block align
  put16(16);           // 位深
  w.insert(w.end(), {'d', 'a', 't', 'a'});
  put32(data_size);
  for (uint32_t i = 0; i < data_size; ++i) w.push_back(0);
  return w;
}

// 最小 PNG：签名 + IHDR(640x480, 8bit, RGBA)
std::array<uint8_t, 33> MakePng() {
  std::array<uint8_t, 33> p{};
  const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::memcpy(p.data(), sig, 8);
  const uint8_t ihdr[4] = {'I', 'H', 'D', 'R'};
  std::memcpy(p.data() + 12, ihdr, 4);
  p[16] = 0x00; p[17] = 0x00; p[18] = 0x02; p[19] = 0x80;  // 640
  p[20] = 0x00; p[21] = 0x00; p[22] = 0x01; p[23] = 0xE0;  // 480
  p[24] = 8;   // 位深
  p[25] = 6;   // 颜色类型 RGBA
  return p;
}

}  // namespace

int main() {
  divaft::HleWire wire;
  const size_t storage = divaft::RegisterStorageDivaxHle(wire);
  const size_t np = divaft::RegisterNpDivaxHle(wire);
  const size_t audio = divaft::RegisterAudioDivaxHle(wire);
  const size_t codec = divaft::RegisterCodecDivaxHle(wire);
  const size_t ui = divaft::RegisterUiDivaxHle(wire);
  const size_t vr = divaft::RegisterVrDivaxHle(wire);
  const size_t unknown = divaft::RegisterUnknownDivaxHle(wire);
  Caller call(wire);
  divaft::DivaxStubSetLogging(false);
  divaft::DivaxStubReset();

  std::printf("[注册] storage %zu + np %zu + audio %zu + codec %zu + ui %zu + vr %zu + unknown %zu\n",
              storage, np, audio, codec, ui, vr, unknown);
  CHECK(storage == 42 && np == 50 && audio == 26 && codec == 27 && ui == 20 && vr == 47 &&
        unknown == 42);

  // ── 存档 ─────────────────────────────────────────────────────────────────
  std::printf("\n[存档]\n");
  const std::string root = MakeTempDir();
  CHECK(!root.empty());
  divaft::DivaxFiosSetGameRoot(root.c_str());
  divaft::DivaxSaveDataSetTitleId("CUSA02908");
  CHECK(call.Call("TywrFKCoLGY", {0}) == 0);

  char dir_name[32] = "slot1";
  SaveDataMount2 mount{};
  mount.user_id = 1;
  mount.dir_name = Ptr(dir_name);
  mount.blocks = 96;
  std::array<uint8_t, 0x40> result{};
  CHECK(call.Call("0z45PIH+SNI", {Ptr(&mount), Ptr(result.data())}) == 0);
  CHECK(std::strcmp(reinterpret_cast<char*>(result.data()), "/savedata0") == 0);
  CHECK(Read<uint64_t>(result.data() + 0x10) == 96);
  CHECK(divaft::DivaxSaveDataMountPoint() == "/savedata0");
  const std::string host = root + "/savedata/CUSA02908/slot1";
  CHECK(divaft::DivaxSaveDataMountHostPath() == host);
  struct stat st{};
  CHECK(::stat(host.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
  // 挂载后 Fios 能直接读该目录（游戏的真实用法）
  CHECK(divaft::DivaxFiosMapPath("/savedata0") == host);

  // 目录名搜索
  std::array<uint8_t, 0x40 + 32> search{};
  CHECK(call.Call("dyIhnXq-0SM", {0, Ptr(search.data())}) == 0);
  CHECK(Read<uint32_t>(search.data()) == 1);
  CHECK(std::strcmp(reinterpret_cast<char*>(search.data() + 0x08), "slot1") == 0);

  // 第二个存档目录
  char dir2[32] = "slot2";
  mount.dir_name = Ptr(dir2);
  CHECK(call.Call("0z45PIH+SNI", {Ptr(&mount), Ptr(result.data())}) == 0);
  CHECK(call.Call("dyIhnXq-0SM", {0, Ptr(search.data())}) == 0);
  CHECK(Read<uint32_t>(search.data()) == 2);

  CHECK(call.Call("BMR4F-Uek3E", {Ptr("/savedata0")}) == 0);
  CHECK(divaft::DivaxSaveDataMountPoint().empty());
  CHECK(call.Call("BMR4F-Uek3E", {Ptr("/savedata0")}) == Err(0x808F0203));  // 未挂载

  // 删除
  char del_dir[32] = "slot2";
  std::array<uint8_t, 0x20> del{};
  std::memcpy(del.data() + 0x08, &(mount.dir_name = Ptr(del_dir)), sizeof(uint64_t));
  CHECK(call.Call("S1GkePI17zQ", {Ptr(del.data())}) == 0);
  CHECK(::stat((root + "/savedata/CUSA02908/slot2").c_str(), &st) != 0);

  // 备份检查：dump 环境没有备份
  std::array<uint8_t, 0x40> backup{};
  CHECK(call.Call("RQOqDbk3bSU", {0, Ptr(backup.data())}) == 0);
  CHECK(Read<uint32_t>(backup.data()) == 0);
  CHECK(call.Call("lU9YRFsgwSU", {0, 0}) == Err(0x808F0211));

  // ── NP ───────────────────────────────────────────────────────────────────
  std::printf("\n[NP]\n");
  int32_t np_state = -1;
  CHECK(call.Call("eQH7nWPcAgc", {1, Ptr(&np_state)}) == 0 && np_state == 0);  // 已登出
  std::array<char, 20> online_id{};
  CHECK(call.Call("XDncXQIJUSk", {1, Ptr(online_id.data())}) == 0);
  CHECK(std::strcmp(online_id.data(), "divax") == 0);
  CHECK(call.Call("2rsFmlGWleQ", {1}) == Err(0x80550006));
  const uint64_t req = call.Call("GpLQDNKICac", {1});
  CHECK(req >= 0x100);
  CHECK(call.Call("S7QTn72PrDw", {req}) == 0);
  const uint64_t areq = call.Call("eiqMCt9UshI", {1});
  int32_t async_result = -1;
  CHECK(call.Call("uqcPJLWL08M", {areq, Ptr(&async_result)}) == 1 && async_result == 0);
  CHECK(call.Call("jyi5p9XWUSs", {areq, 0, Ptr(&async_result)}) == 0);
  CHECK(call.Call("S7QTn72PrDw", {areq}) == 0);
  CHECK(call.Call("uqcPJLWL08M", {areq, Ptr(&async_result)}) == Err(0x80550014));
  // 在线存档：离线一律 SIGNED_OUT
  CHECK(call.Call("4NrufkNCkiE", {0, 0, 0, 0}) == Err(0x80550006));
  CHECK(call.Call("XOzszO4ONWU", {0, 0, 0, 0}) == Err(0x80550006));

  // 奖杯：本机侧可解锁、可查询
  int32_t trophy_ctx = 0, trophy_handle = 0;
  CHECK(call.Call("XbkjbobZlCY", {Ptr(&trophy_ctx), 1, 0, 0}) == 0 && trophy_ctx != 0);
  CHECK(call.Call("TJCAxto9SEU", {trophy_ctx, 0}) == 0);
  CHECK(call.Call("q7U6tEAQf7c", {Ptr(&trophy_handle)}) == 0 && trophy_handle != 0);
  int32_t platinum = 0;
  CHECK(call.Call("28xmRUFao68", {trophy_ctx, trophy_handle, 3, Ptr(&platinum)}) == 0);
  CHECK(platinum == -1);
  CHECK(divaft::DivaxNpUnlockedTrophyCount() == 1);
  std::array<uint8_t, 8> flags{};
  uint32_t trophy_count = 8;
  CHECK(call.Call("LHuSmO3SLd8", {trophy_ctx, trophy_handle, Ptr(flags.data()), Ptr(&trophy_count)}) == 0);
  CHECK((flags[0] & 0x08) != 0);  // trophy 3 已解锁
  CHECK(call.Call("GNcF4oidY0Y", {trophy_handle}) == 0);
  CHECK(call.Call("E1Wrwd07Lr8", {trophy_ctx}) == 0);

  int32_t net_state = -1;
  CHECK(call.Call("uBPlr0lbuiI", {Ptr(&net_state)}) == 0 && net_state == 1);

  // ── 音频 ─────────────────────────────────────────────────────────────────
  std::printf("\n[音频]\n");
  int32_t system = 0;
  std::array<uint8_t, 0x40> sys_option{};
  CHECK(call.Call("mPYgU4oYpuY", {Ptr(sys_option.data()), 0, Ptr(&system)}) == 0 && system != 0);
  int32_t rack = 0;
  CHECK(call.Call("U546k6orxQo", {system, 0, 0, 0, Ptr(&rack)}) == 0 && rack != 0);
  int32_t voice = 0;
  CHECK(call.Call("MwmHz8pAdAo", {rack, 0, Ptr(&voice)}) == 0 && voice != 0);
  CHECK(call.Call("MwmHz8pAdAo", {rack, 1, Ptr(&voice)}) == Err(0x804A0001));  // 只有一个 voice
  std::array<uint8_t, 0x20> rack_info{};
  CHECK(call.Call("M4LYATRhRUE", {rack, Ptr(rack_info.data()), rack_info.size()}) == 0);
  CHECK(Read<uint32_t>(rack_info.data()) == 1);  // numVoices
  CHECK(divaft::DivaxAudioNodeCount() == 3);

  // VoiceControl：cmd=1 进入播放
  uint32_t cmd_on = 1;
  CHECK(call.Call("uu94irFOGpA", {voice, Ptr(&cmd_on)}) == 0);
  uint32_t state_flags = 0;
  CHECK(call.Call("rEh728kXk3w", {voice, Ptr(&state_flags)}) == 0 && state_flags == 1);
  uint32_t cmd_off = 0;
  CHECK(call.Call("uu94irFOGpA", {voice, Ptr(&cmd_off)}) == 0);
  CHECK(call.Call("rEh728kXk3w", {voice, Ptr(&state_flags)}) == 0 && state_flags == 0);

  // SystemRender：输出缓冲被写成静音
  std::array<float, 256> pcm;
  pcm.fill(1.0f);
  std::array<uint8_t, 0x20> render_info{};
  *reinterpret_cast<uint64_t*>(render_info.data() + 0x00) = Ptr(pcm.data());
  *reinterpret_cast<uint32_t*>(render_info.data() + 0x08) = 64;  // numSamples
  *reinterpret_cast<uint32_t*>(render_info.data() + 0x0C) = 2;   // channels
  CHECK(call.Call("i0VnXM-C9fc", {system, Ptr(render_info.data()), 1}) == 0);
  CHECK(pcm[0] == 0.0f && pcm[127] == 0.0f);
  CHECK(divaft::DivaxAudioRenderedFrames() == 64);

  // ParseWaveformData：真解析 WAV
  const auto wav = MakeWav();
  std::array<uint8_t, 0x60> wave_info{};
  CHECK(call.Call("hyVLT2VlOYk", {Ptr(wav.data()), wav.size(), Ptr(wave_info.data())}) == 0);
  CHECK(Read<uint32_t>(wave_info.data() + 0x14) == 16);  // numSamples = 32B / 2B
  CHECK(Read<uint32_t>(wave_info.data() + 0x18) == 2);   // audioUnitSize
  CHECK(call.Call("hyVLT2VlOYk", {Ptr("ATRAC9"), 6, Ptr(wave_info.data())}) == Err(0x804A0001));

  CHECK(call.Call("u-WrYDaJA3k", {system}) == 0);
  CHECK(divaft::DivaxAudioNodeCount() == 0);

  // ── 编解码 ───────────────────────────────────────────────────────────────
  std::printf("\n[编解码]\n");
  const auto png = MakePng();
  int32_t png_dec = 0;
  CHECK(call.Call("m0uW+8pFyaw", {0, Ptr(&png_dec)}) == 0 && png_dec != 0);
  std::array<uint8_t, 0x40> png_info{};
  CHECK(call.Call("U6h4e5JRPaQ", {png_dec, Ptr(png.data()), png.size(), Ptr(png_info.data())}) == 0);
  CHECK(Read<uint32_t>(png_info.data()) == 640);
  CHECK(Read<uint32_t>(png_info.data() + 4) == 480);
  CHECK(png_info[8] == 8 && png_info[9] == 4);  // 位深 / 通道
  CHECK(call.Call("WC216DD3El4", {png_dec, 0, 0, 0}) == Err(0x80000000));  // 解码未实现
  CHECK(call.Call("U6h4e5JRPaQ", {png_dec, Ptr("not a png"), 9, Ptr(png_info.data())}) ==
        Err(0x80000001));
  CHECK(call.Call("QbD+eENEwo8", {png_dec}) == 0);

  divaft::DivaxImageInfo info{};
  CHECK(divaft::DivaxCodecParseHeader(png.data(), png.size(), true, &info));
  CHECK(info.width == 640 && info.height == 480 && info.channels == 4);
  CHECK(!divaft::DivaxCodecParseHeader(png.data(), png.size(), false, &info));

  int32_t vdec = 0;
  CHECK(call.Call("CNNRoRYd8XI", {0, Ptr(&vdec)}) == 0 && vdec != 0);
  // SceVideodec2MemoryInfo 是 0x20 字节，不能只传一个 uint64_t（HLE 会清零整块）
  std::array<uint8_t, 0x20> mem_info{};
  CHECK(call.Call("qqMCwlULR+E", {0, Ptr(mem_info.data())}) == 0 &&
        Read<uint64_t>(mem_info.data()) == (8u << 20));
  CHECK(call.Call("852F5+q6+iM", {vdec, 0, 0, 0}) == Err(0x80000000));
  CHECK(call.Call("jwImxXRGSKA", {vdec}) == 0);

  // ── UI ───────────────────────────────────────────────────────────────────
  std::printf("\n[UI]\n");
  CHECK(call.Call("NUeBrN7hzf0", {0}) == 0);
  CHECK(call.Call("IADmD4tScBY", {}) == 3);  // FINISHED
  std::array<uint8_t, 0x20> dlg_result{};
  CHECK(call.Call("x01jxu+vxlc", {Ptr(dlg_result.data())}) == 0);
  CHECK(Read<int32_t>(dlg_result.data()) == 1);  // 取消
  CHECK(call.Call("gyTyVn+bXMw", {}) == 0);
  CHECK(call.Call("IADmD4tScBY", {}) == Err(0x80290003));
  CHECK(call.Call("b06Hh0DPEaE", {0}) == 0);
  CHECK(call.Call("6fIC3XKt2k0", {}) == 3);
  CHECK(call.Call("2xxUtuC-RzE", {}) == 0 && divaft::DivaxUiScreenshotEnabled());
  CHECK(call.Call("tIYf0W5VTi8", {}) == 0 && !divaft::DivaxUiScreenshotEnabled());
  CHECK(call.Call("RaqxZIf6DvE", {0, 0, 0, 0, 0}) == Err(0x802A0001));

  // ── VR ───────────────────────────────────────────────────────────────────
  std::printf("\n[VR]\n");
  CHECK(call.Call("d2g5Ij7EUzo", {1, 0, 0, 0}) == Err(0x81110004));  // 设备未连接
  CHECK(call.Call("d2g5Ij7EUzo", {1, 3, 0, 0}) == Err(0x81110009));  // 参数非法
  CHECK(call.Call("dntZTJ7meIU", {}) == Err(0x81110003));
  CHECK(!divaft::DivaxVrHmdAvailable());
  CHECK(call.Call("p6n3Npi3YY4", {0}) == 0);                        // 摄像头未连接
  CHECK(call.Call("BHn83xrF92E", {0, 0, 0, 0}) == Err(0x802A0001));
  CHECK(call.Call("HzC60MfjJxU", {0, 0, 0, 0}) == Err(0x802A0001)); // Move 未连接
  int32_t tracker_dev = 0;
  CHECK(call.Call("QkRl7pART9M", {}) == 0);
  CHECK(call.Call("sIh8GwcevaQ", {0, Ptr(&tracker_dev)}) == 0 && tracker_dev != 0);
  CHECK(call.Call("IBv4P3q1pQ0", {}) == 0);

  // ── 未知导入 ─────────────────────────────────────────────────────────────
  std::printf("\n[未知导入]\n");
  CHECK(divaft::DivaxUnknownCount() == 42);
  CHECK(call.Bound("kBwCPsYX-m4") && call.Bound("1HXxo-+1qCw") && call.Bound("0K1yQ6Lv-Yc"));
  CHECK(call.Call("kBwCPsYX-m4", {1, 2, 3}) == 0);
  CHECK(call.Call("kBwCPsYX-m4", {}) == 0);
  uint64_t unknown_calls = 0;
  for (const auto& s : divaft::DivaxStubStats()) {
    if (s.name.find("kBwCPsYX-m4") != std::string::npos) unknown_calls = s.calls;
  }
  CHECK(unknown_calls == 2);

  divaft::DivaxNpReset();
  divaft::DivaxAudioReset();
  divaft::DivaxCodecReset();
  divaft::DivaxUiReset();
  divaft::DivaxVrReset();
  divaft::DivaxSaveDataReset();
  return Summary("platform");
}
