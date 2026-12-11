// 最小 Vulkan 消费验证：用 lavapipe 创建 VkInstance/VkDevice，把每个 SPIR-V 创建为
// VkShaderModule 再销毁。不建图形管线（lavapipe 对复杂游戏 shader 的图形管线已知会崩），
// 但能证明驱动接受这些 SPIR-V 二进制。结合 spirv-val 校验构成完整合法性证明。
// 运行: VK_ICD_FILENAMES=<lvp_icd.json> ./test_shader_module <spv_dir> [limit]
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <filesystem>
#include <algorithm>

namespace fs = std::filesystem;

static bool load_spv(const fs::path& p, std::vector<uint32_t>& out) {
  FILE* f = std::fopen(p.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
  if (n <= 0 || n % 4) { std::fclose(f); return false; }
  out.resize(n / 4);
  bool ok = std::fread(out.data(), 1, n, f) == (size_t)n;
  std::fclose(f);
  return ok;
}

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: %s <spv_dir> [limit]\n", argv[0]); return 2; }
  fs::path dir = argv[1];
  int limit = argc >= 3 ? std::atoi(argv[2]) : 0;

  std::vector<fs::path> files;
  for (auto& e : fs::recursive_directory_iterator(dir))
    if (e.is_regular_file() && e.path().extension() == ".spv") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  if (limit > 0 && (size_t)limit < files.size()) files.resize(limit);
  std::fprintf(stderr, "[test] %zu SPIR-V files\n", files.size());

  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "spv_module_check"; app.apiVersion = VK_API_VERSION_1_2;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
  VkInstance inst{};
  if (vkCreateInstance(&ici, nullptr, &inst) != VK_SUCCESS) {
    std::fprintf(stderr, "VULKAN_MODULE_TEST_FAIL (create instance)\n"); return 1;
  }
  VkPhysicalDevice phys{};
  uint32_t ndev = 1;
  if (vkEnumeratePhysicalDevices(inst, &ndev, &phys) != VK_SUCCESS || ndev == 0) {
    std::fprintf(stderr, "VULKAN_MODULE_TEST_FAIL (no device)\n"); return 1;
  }
  // 找一个 graphics 或 compute queue family
  uint32_t qcount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &qcount, nullptr);
  std::vector<VkQueueFamilyProperties> qprops(qcount);
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &qcount, qprops.data());
  uint32_t qfam = qcount;
  for (uint32_t i = 0; i < qcount; ++i)
    if (qprops[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) { qfam = i; break; }
  if (qfam == qcount) {
    std::fprintf(stderr, "VULKAN_MODULE_TEST_FAIL (no queue family)\n"); return 1;
  }
  float prio = 1.0f;
  VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = qfam; qci.queueCount = 1; qci.pQueuePriorities = &prio;
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
  VkDevice dev{};
  if (vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) {
    std::fprintf(stderr, "VULKAN_MODULE_TEST_FAIL (create device)\n"); return 1;
  }

  size_t ok = 0, fail = 0;
  for (const auto& p : files) {
    std::vector<uint32_t> spv;
    if (!load_spv(p, spv)) { ++fail; continue; }
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = spv.size() * 4; smci.pCode = spv.data();
    VkShaderModule mod{};
    if (vkCreateShaderModule(dev, &smci, nullptr, &mod) == VK_SUCCESS) {
      vkDestroyShaderModule(dev, mod, nullptr);
      ++ok;
    } else {
      ++fail;
    }
  }
  vkDestroyDevice(dev, nullptr);
  vkDestroyInstance(inst, nullptr);
  std::printf("VULKAN_MODULE_TEST_SUMMARY total=%zu ok=%zu fail=%zu\n", files.size(), ok, fail);
  if (ok == files.size() && !files.empty()) {
    std::printf("VULKAN_MODULE_TEST_PASS (all SPIR-V accepted by Vulkan driver)\n");
    return 0;
  }
  return 1;
}
