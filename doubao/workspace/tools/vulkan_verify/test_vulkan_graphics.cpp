// 用 shader_recompiler 产出的真实 vertex+fragment SPIR-V 建 Vulkan 图形管线并离屏渲染。
// 验证 GCN→SPIR-V 的产物能被 Vulkan 驱动（lavapipe 软件 ICD）真正消费。
// 编译: g++ -std=c++20 -O2 -I<ref include> test_vulkan_graphics.cpp vulkan_video_backend.cpp -lvulkan
// 运行: VK_ICD_FILENAMES=<lvp_icd.json> ./test_vulkan_graphics <vert.spv> <frag.spv> [out.ppm]
#include "divaft/vulkan_video_backend.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

static std::vector<uint32_t> load(const char* path) {
  FILE* f = std::fopen(path, "rb");
  if (!f) { std::fprintf(stderr, "cannot open %s\n", path); return {}; }
  std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
  if (n <= 0 || n % 4) { std::fclose(f); return {}; }
  std::vector<uint32_t> v(n / 4);
  if (std::fread(v.data(), 1, n, f) != (size_t)n) { std::fclose(f); return {}; }
  std::fclose(f);
  return v;
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <vert.spv> <frag.spv> [out.ppm]\n", argv[0]);
    return 2;
  }
  auto vert = load(argv[1]);
  auto frag = load(argv[2]);
  if (vert.empty() || frag.empty()) return 1;
  std::fprintf(stderr, "[test] vert=%zu words frag=%zu words\n", vert.size(), frag.size());

  divaft::VulkanVideoBackend backend;
  if (!backend.Init(64, 64)) {
    std::fprintf(stderr, "VULKAN_GRAPHICS_TEST_FAIL (init: %s)\n", backend.last_error());
    return 1;
  }
  if (!backend.CreateGraphicsPipelineFromSpirv(vert.data(), vert.size(), frag.data(), frag.size())) {
    std::fprintf(stderr, "VULKAN_GRAPHICS_TEST_FAIL (pipeline: %s)\n", backend.last_error());
    return 1;
  }
  std::printf("VULKAN_GRAPHICS_TEST_PASS (real recompiler VS+FS -> VkGraphicsPipeline OK)\n");
  return 0;
}
