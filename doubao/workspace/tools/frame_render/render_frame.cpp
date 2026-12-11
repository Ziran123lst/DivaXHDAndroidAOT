// divaft — 离线首帧渲染器。
//
// 目标：让「真实游戏 shader」在真实 Vulkan 上产出像素，验证移植链的渲染末端。
//
// 做法：
//   顶点阶段 = 合成全屏三角形（脚手架，输出 32 路属性，attr0 = UV）
//   片元阶段 = shader_ps4.farc 解密→GCN→SPIR-V 得到的**真实游戏 shader**
//   描述符布局 = 从片元 SPIR-V 的装饰自动推导（不手写）
//   绘制录制   = 走 divaft::VulkanCommandDispatcher（与移植链同一套分派器）
//   结果       = 离屏渲染 → 回读 → 写 PPM（脚本再转 PNG）+ 像素统计
//
// 之所以顶点阶段用脚手架：真实顶点着色器从 GNM user data 的 buffer 描述符
// 读取顶点/骨骼数据（AuxData.buf_offsets 指向 SSBO），离线没有运行时数据。
// 后处理族（gaussian_filter / pp_tone_map 等）的片元着色器只依赖输入纹理与
// UV，因此可以用合成几何完整驱动——这正是"看到画面"的最短闭环。
//
// 编译与运行见 build_and_run.sh。
// SPDX-License-Identifier: GPL-2.0-or-later
#include "spirv_meta.h"
#include "divaft/divax_vulkan_cmd.h"
#include "divaft/vulkan_cmd_dispatch.h"
#ifdef DIVAX_GNM
#include "gnm_commands.h"
#endif

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kWidth = 512;
constexpr uint32_t kHeight = 512;
constexpr uint32_t kTexSize = 256;
constexpr uint32_t kPushBytes = 64;

void Die(const char* msg) {
  std::fprintf(stderr, "FATAL: %s\n", msg);
  std::exit(1);
}

uint32_t FindMemType(VkPhysicalDevice p, uint32_t bits, VkMemoryPropertyFlags props) {
  VkPhysicalDeviceMemoryProperties mp;
  vkGetPhysicalDeviceMemoryProperties(p, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
    if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
  return UINT32_MAX;
}

struct Buffer {
  VkBuffer buf = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
};

Buffer MakeBuffer(VkDevice dev, VkPhysicalDevice phys, VkDeviceSize size,
                  VkBufferUsageFlags usage, VkMemoryPropertyFlags props) {
  Buffer b;
  b.size = size;
  VkBufferCreateInfo bci{};
  bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bci.size = size;
  bci.usage = usage;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateBuffer(dev, &bci, nullptr, &b.buf) != VK_SUCCESS) Die("vkCreateBuffer");
  VkMemoryRequirements mr;
  vkGetBufferMemoryRequirements(dev, b.buf, &mr);
  VkMemoryAllocateInfo mai{};
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = mr.size;
  mai.memoryTypeIndex = FindMemType(phys, mr.memoryTypeBits, props);
  if (mai.memoryTypeIndex == UINT32_MAX) Die("no suitable memory type");
  if (vkAllocateMemory(dev, &mai, nullptr, &b.mem) != VK_SUCCESS) Die("vkAllocateMemory");
  if (vkBindBufferMemory(dev, b.buf, b.mem, 0) != VK_SUCCESS) Die("vkBindBufferMemory");
  return b;
}

void* MapBuffer(VkDevice dev, Buffer& b) {
  void* p = nullptr;
  if (vkMapMemory(dev, b.mem, 0, b.size, 0, &p) != VK_SUCCESS) Die("vkMapMemory");
  return p;
}

struct Image {
  VkImage img = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
};

Image MakeImage(VkDevice dev, VkPhysicalDevice phys, uint32_t w, uint32_t h,
                VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
  Image im;
  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.format = fmt;
  ici.extent = {w, h, 1};
  ici.mipLevels = 1;
  ici.arrayLayers = 1;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.usage = usage;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (vkCreateImage(dev, &ici, nullptr, &im.img) != VK_SUCCESS) Die("vkCreateImage");
  VkMemoryRequirements mr;
  vkGetImageMemoryRequirements(dev, im.img, &mr);
  VkMemoryAllocateInfo mai{};
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = mr.size;
  mai.memoryTypeIndex = FindMemType(phys, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mai.memoryTypeIndex == UINT32_MAX)
    mai.memoryTypeIndex = FindMemType(phys, mr.memoryTypeBits, 0);
  if (vkAllocateMemory(dev, &mai, nullptr, &im.mem) != VK_SUCCESS) Die("image alloc");
  if (vkBindImageMemory(dev, im.img, im.mem, 0) != VK_SUCCESS) Die("bind image");

  VkImageViewCreateInfo vci{};
  vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vci.image = im.img;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = fmt;
  vci.subresourceRange.aspectMask = aspect;
  vci.subresourceRange.levelCount = 1;
  vci.subresourceRange.layerCount = 1;
  if (vkCreateImageView(dev, &vci, nullptr, &im.view) != VK_SUCCESS) Die("vkCreateImageView");
  return im;
}

void TransitionLayout(VkDevice dev, VkCommandBuffer cb, VkImage img,
                      VkImageLayout from, VkImageLayout to,
                      VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage,
                      VkAccessFlags src_access, VkAccessFlags dst_access,
                      VkImageAspectFlags aspect) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = img;
  b.subresourceRange.aspectMask = aspect;
  b.subresourceRange.levelCount = 1;
  b.subresourceRange.layerCount = 1;
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  vkCmdPipelineBarrier(cb, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// 生成测试图案：色条 + 渐变 + 棋盘 + 圆，便于观察后处理效果。
void FillPattern(uint8_t* px, uint32_t w, uint32_t h) {
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const float u = float(x) / float(w - 1);
      const float v = float(y) / float(h - 1);
      int bar = int(u * 6.0f);
      if (bar > 5) bar = 5;
      if (bar < 0) bar = 0;
      static const uint8_t bars[6][3] = {
          {235, 235, 235}, {235, 200, 40}, {40, 200, 235},
          {40, 200, 90},   {210, 60, 70},  {140, 90, 200}};
      float r = bars[bar][0] / 255.0f;
      float g = bars[bar][1] / 255.0f;
      float b = bars[bar][2] / 255.0f;
      // 垂直渐变
      const float grad = 0.45f + 0.55f * (1.0f - v);
      r *= grad; g *= grad; b *= grad;
      // 棋盘
      if (((x / 32) + (y / 32)) & 1) { r *= 0.82f; g *= 0.82f; b *= 0.82f; }
      // 中心圆
      const float dx = u - 0.5f, dy = v - 0.5f;
      if (dx * dx + dy * dy < 0.055f) { r = 0.95f; g = 0.95f; b = 0.98f; }
      const size_t o = (size_t(y) * w + x) * 4;
      px[o + 0] = uint8_t(r * 255.0f);
      px[o + 1] = uint8_t(g * 255.0f);
      px[o + 2] = uint8_t(b * 255.0f);
      px[o + 3] = 255;
    }
  }
}

// 读 PPM(P6) 到 RGBA 缓冲；失败返回 false。
bool LoadPpm(const std::string& path, std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  char magic[3] = {0, 0, 0};
  if (std::fscanf(f, "%2s", magic) != 1 || std::strcmp(magic, "P6") != 0) {
    std::fclose(f);
    return false;
  }
  int maxval = 0;
  unsigned iw = 0, ih = 0;
  if (std::fscanf(f, "%u %u %d", &iw, &ih, &maxval) != 3 || iw == 0 || ih == 0) {
    std::fclose(f);
    return false;
  }
  std::fgetc(f);  // 单个空白
  std::vector<uint8_t> rgb(size_t(iw) * ih * 3);
  const size_t got = std::fread(rgb.data(), 1, rgb.size(), f);
  std::fclose(f);
  if (got != rgb.size()) return false;
  w = iw;
  h = ih;
  rgba.resize(size_t(iw) * ih * 4);
  for (size_t i = 0; i < size_t(iw) * ih; ++i) {
    rgba[i * 4 + 0] = rgb[i * 3 + 0];
    rgba[i * 4 + 1] = rgb[i * 3 + 1];
    rgba[i * 4 + 2] = rgb[i * 3 + 2];
    rgba[i * 4 + 3] = 255;
  }
  return true;
}

struct Args {
  std::string fp_path;
  std::string vp_path;
  std::string out_path = "/tmp/frame.ppm";
  std::string input_path;   // 可选：读上一趟 PPM 作为输入纹理
  std::string family = "";
  uint32_t width = kWidth;
  uint32_t height = kHeight;
  int clear_r = 12, clear_g = 14, clear_b = 22;
  bool gnm = false;                       // 用 GNM 驱动 HLE 构造绘制命令
  std::string contract = "data/contract_divax.tsv";
  std::string dcb_out;                    // 非空则把 DCB 原始字节写盘
};

Args ParseArgs(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    std::string s = argv[i];
    auto next = [&](const char* what) -> std::string {
      if (i + 1 >= argc) Die(what);
      return argv[++i];
    };
    if (s == "--fp") a.fp_path = next("--fp 需要路径");
    else if (s == "--vp") a.vp_path = next("--vp 需要路径");
    else if (s == "--out") a.out_path = next("--out 需要路径");
    else if (s == "--family") a.family = next("--family 需要名字");
    else if (s == "--input") a.input_path = next("--input 需要路径");
    else if (s == "--width") a.width = uint32_t(std::atoi(next("--width").c_str()));
    else if (s == "--height") a.height = uint32_t(std::atoi(next("--height").c_str()));
    else if (s == "--gnm") a.gnm = true;
    else if (s == "--contract") a.contract = next("--contract 需要路径");
    else if (s == "--dcb-out") a.dcb_out = next("--dcb-out 需要路径");
    else Die("未知参数（支持 --fp --vp --out --family --width --height --gnm --contract --dcb-out）");
  }
  if (a.fp_path.empty()) Die("必须指定 --fp <片元 .spv>");
  return a;
}

}  // namespace

int main(int argc, char** argv) {
  const Args args = ParseArgs(argc, argv);

  // ── 读取 shader 元信息 ────────────────────────────────────────────────
  const divaft::SpirvMeta fp = divaft::ParseSpirvFile(args.fp_path.c_str());
  if (!fp.ok) {
    std::fprintf(stderr, "片元 shader 解析失败: %s\n", fp.error.c_str());
    return 2;
  }
  std::string vp_path = args.vp_path;
  if (vp_path.empty()) vp_path = "tools/frame_render/fs_triangle.vert.spv";
  const divaft::SpirvMeta vp = divaft::ParseSpirvFile(vp_path.c_str());
  if (!vp.ok) {
    std::fprintf(stderr, "顶点 shader 解析失败: %s\n", vp.error.c_str());
    return 2;
  }
  std::printf("[shader] fp inputs=%u outputs=%u descriptors=%zu push=%u\n",
              fp.num_inputs, fp.num_outputs, fp.descriptors.size(), fp.push_constant_bytes);
  for (const auto& d : fp.descriptors)
    std::printf("[shader]   set=%u binding=%u kind=%s name=%s\n",
                d.set, d.binding, divaft::DescKindName(d.kind), d.name.c_str());

  // ── Vulkan 初始化 ────────────────────────────────────────────────────
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ici.pApplicationInfo = &app;
  VkInstance instance = VK_NULL_HANDLE;
  if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) Die("vkCreateInstance");

  uint32_t phys_count = 1;
  VkPhysicalDevice phys = VK_NULL_HANDLE;
  if (vkEnumeratePhysicalDevices(instance, &phys_count, &phys) != VK_SUCCESS || phys_count == 0)
    Die("no physical device");

  VkPhysicalDeviceProperties props{};
  vkGetPhysicalDeviceProperties(phys, &props);
  std::printf("[device] %s api=%u.%u.%u\n", props.deviceName,
              VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
              VK_VERSION_PATCH(props.apiVersion));

  uint32_t qf_count = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &qf_count, nullptr);
  std::vector<VkQueueFamilyProperties> qf(qf_count);
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &qf_count, qf.data());
  uint32_t qf_graphics = UINT32_MAX;
  for (uint32_t i = 0; i < qf_count; ++i)
    if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf_graphics = i; break; }
  if (qf_graphics == UINT32_MAX) Die("no graphics queue");

  const float prio = 1.0f;
  VkDeviceQueueCreateInfo qci{};
  qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  qci.queueFamilyIndex = qf_graphics;
  qci.queueCount = 1;
  qci.pQueuePriorities = &prio;
  VkDeviceCreateInfo dci{};
  dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  VkDevice dev = VK_NULL_HANDLE;
  if (vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) Die("vkCreateDevice");
  VkQueue queue = VK_NULL_HANDLE;
  vkGetDeviceQueue(dev, qf_graphics, 0, &queue);

  // ── 描述符布局（由片元 shader 自动推导） ──────────────────────────────
  // 同一 set 内按 binding 建 layout binding
  std::map<uint32_t, std::vector<VkDescriptorSetLayoutBinding>> by_set;
  for (const auto& d : fp.descriptors) {
    VkDescriptorSetLayoutBinding b{};
    b.binding = d.binding;
    b.descriptorCount = 1;
    switch (d.kind) {
      case divaft::DescKind::SampledImage: b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; break;
      case divaft::DescKind::Sampler: b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; break;
      case divaft::DescKind::CombinedImageSampler:
        b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; break;
      case divaft::DescKind::StorageBuffer:
      case divaft::DescKind::Other: b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; break;
    }
    b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
    by_set[d.set].push_back(b);
  }
  if (by_set.empty()) {
    // 无描述符的 shader 也要有一个空 set 以便统一路径
    by_set[0] = {};
  }
  std::vector<VkDescriptorSetLayout> set_layouts;
  for (auto& kv : by_set) {
    VkDescriptorSetLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    lci.bindingCount = uint32_t(kv.second.size());
    lci.pBindings = kv.second.empty() ? nullptr : kv.second.data();
    VkDescriptorSetLayout l = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(dev, &lci, nullptr, &l) != VK_SUCCESS)
      Die("vkCreateDescriptorSetLayout");
    set_layouts.push_back(l);
  }

  VkPushConstantRange pcr{};
  pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pcr.offset = 0;
  pcr.size = kPushBytes;
  VkPipelineLayoutCreateInfo plci{};
  plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  plci.setLayoutCount = uint32_t(set_layouts.size());
  plci.pSetLayouts = set_layouts.data();
  plci.pushConstantRangeCount = 1;
  plci.pPushConstantRanges = &pcr;
  VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
  if (vkCreatePipelineLayout(dev, &plci, nullptr, &pipe_layout) != VK_SUCCESS)
    Die("vkCreatePipelineLayout");

  // ── 资源：测试纹理、采样器、存储缓冲 ─────────────────────────────────
  const VkFormat kFmt = VK_FORMAT_R8G8B8A8_UNORM;
  uint32_t tex_w = kTexSize, tex_h = kTexSize;
  std::vector<uint8_t> tex_pixels;
  if (!args.input_path.empty()) {
    if (!LoadPpm(args.input_path, tex_pixels, tex_w, tex_h)) {
      std::fprintf(stderr, "读取输入图像失败: %s\n", args.input_path.c_str());
      return 6;
    }
    std::printf("[input] %s %ux%u\n", args.input_path.c_str(), tex_w, tex_h);
  } else {
    tex_pixels.resize(size_t(kTexSize) * kTexSize * 4);
    FillPattern(tex_pixels.data(), kTexSize, kTexSize);
  }
  Image tex = MakeImage(dev, phys, tex_w, tex_h, kFmt,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT);
  Buffer tex_stage = MakeBuffer(dev, phys, VkDeviceSize(tex_w) * tex_h * 4,
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  {
    void* p = MapBuffer(dev, tex_stage);
    std::memcpy(p, tex_pixels.data(), tex_pixels.size());
    vkUnmapMemory(dev, tex_stage.mem);
  }

  VkSamplerCreateInfo sci{};
  sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sci.magFilter = VK_FILTER_LINEAR;
  sci.minFilter = VK_FILTER_LINEAR;
  sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sci.maxLod = 1.0f;
  VkSampler sampler = VK_NULL_HANDLE;
  if (vkCreateSampler(dev, &sci, nullptr, &sampler) != VK_SUCCESS) Die("vkCreateSampler");

  // 存储缓冲：真实 shader 会按 AuxData.buf_offsets 读取；离线无数据，给零填充大缓冲
  Buffer ssbo = MakeBuffer(dev, phys, 1u << 20, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  {
    void* p = MapBuffer(dev, ssbo);
    std::memset(p, 0, size_t(ssbo.size));
    vkUnmapMemory(dev, ssbo.mem);
  }

  // 渲染目标
  Image rt = MakeImage(dev, phys, args.width, args.height, kFmt,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT);
  Buffer readback = MakeBuffer(dev, phys, VkDeviceSize(args.width) * args.height * 4,
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

  // ── 描述符池与集合 ──────────────────────────────────────────────────
  std::map<VkDescriptorType, uint32_t> counts;
  for (const auto& kv : by_set)
    for (const auto& b : kv.second) counts[b.descriptorType]++;
  std::vector<VkDescriptorPoolSize> pool_sizes;
  for (auto& kv : counts) pool_sizes.push_back({kv.first, kv.second});
  VkDescriptorPoolCreateInfo dpci{};
  dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  dpci.maxSets = uint32_t(set_layouts.size());
  dpci.poolSizeCount = uint32_t(pool_sizes.size());
  dpci.pPoolSizes = pool_sizes.empty() ? nullptr : pool_sizes.data();
  VkDescriptorPool desc_pool = VK_NULL_HANDLE;
  if (vkCreateDescriptorPool(dev, &dpci, nullptr, &desc_pool) != VK_SUCCESS)
    Die("vkCreateDescriptorPool");

  VkDescriptorSetAllocateInfo dsai{};
  dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  dsai.descriptorPool = desc_pool;
  dsai.descriptorSetCount = uint32_t(set_layouts.size());
  dsai.pSetLayouts = set_layouts.data();
  std::vector<VkDescriptorSet> sets(set_layouts.size());
  if (vkAllocateDescriptorSets(dev, &dsai, sets.data()) != VK_SUCCESS)
    Die("vkAllocateDescriptorSets");

  // 按推导出的绑定写入真实资源
  {
    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorImageInfo> img_infos;
    std::vector<VkDescriptorBufferInfo> buf_infos;
    img_infos.reserve(fp.descriptors.size());
    buf_infos.reserve(fp.descriptors.size());
    for (const auto& d : fp.descriptors) {
      VkWriteDescriptorSet w{};
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = sets[0];
      w.dstBinding = d.binding;
      w.descriptorCount = 1;
      switch (d.kind) {
        case divaft::DescKind::SampledImage:
        case divaft::DescKind::CombinedImageSampler: {
          VkDescriptorImageInfo ii{};
          ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
          ii.imageView = tex.view;
          ii.sampler = (d.kind == divaft::DescKind::CombinedImageSampler) ? sampler : VK_NULL_HANDLE;
          img_infos.push_back(ii);
          w.descriptorType = (d.kind == divaft::DescKind::CombinedImageSampler)
                                 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                 : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
          w.pImageInfo = &img_infos.back();
          break;
        }
        case divaft::DescKind::Sampler: {
          VkDescriptorImageInfo ii{};
          ii.sampler = sampler;
          img_infos.push_back(ii);
          w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
          w.pImageInfo = &img_infos.back();
          break;
        }
        default: {
          VkDescriptorBufferInfo bi{};
          bi.buffer = ssbo.buf;
          bi.offset = 0;
          bi.range = VK_WHOLE_SIZE;
          buf_infos.push_back(bi);
          w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
          w.pBufferInfo = &buf_infos.back();
          break;
        }
      }
      writes.push_back(w);
    }
    if (!writes.empty())
      vkUpdateDescriptorSets(dev, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }

  // ── render pass / framebuffer ───────────────────────────────────────
  VkAttachmentDescription att{};
  att.format = kFmt;
  att.samples = VK_SAMPLE_COUNT_1_BIT;
  att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  att.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkAttachmentReference att_ref{};
  att_ref.attachment = 0;
  att_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkSubpassDescription sub{};
  sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sub.colorAttachmentCount = 1;
  sub.pColorAttachments = &att_ref;
  VkSubpassDependency dep{};
  dep.srcSubpass = VK_SUBPASS_EXTERNAL;
  dep.dstSubpass = 0;
  dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dep.srcAccessMask = 0;
  dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkRenderPassCreateInfo rpci{};
  rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  rpci.attachmentCount = 1;
  rpci.pAttachments = &att;
  rpci.subpassCount = 1;
  rpci.pSubpasses = &sub;
  rpci.dependencyCount = 1;
  rpci.pDependencies = &dep;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  if (vkCreateRenderPass(dev, &rpci, nullptr, &render_pass) != VK_SUCCESS)
    Die("vkCreateRenderPass");

  VkFramebufferCreateInfo fbci{};
  fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fbci.renderPass = render_pass;
  fbci.attachmentCount = 1;
  fbci.pAttachments = &rt.view;
  fbci.width = args.width;
  fbci.height = args.height;
  fbci.layers = 1;
  VkFramebuffer fb = VK_NULL_HANDLE;
  if (vkCreateFramebuffer(dev, &fbci, nullptr, &fb) != VK_SUCCESS) Die("vkCreateFramebuffer");

  // ── 图形管线 ────────────────────────────────────────────────────────
  auto load_module = [&](const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) Die("打开 shader 失败");
    std::fseek(f, 0, SEEK_END);
    const long len = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint32_t> code(size_t(len) / 4);
    if (std::fread(code.data(), 1, size_t(len), f) != size_t(len)) Die("读 shader 失败");
    std::fclose(f);
    VkShaderModuleCreateInfo smci{};
    smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = size_t(len);
    smci.pCode = code.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &smci, nullptr, &mod) != VK_SUCCESS) Die("vkCreateShaderModule");
    return mod;
  };
  VkShaderModule vert_mod = load_module(vp_path);
  VkShaderModule frag_mod = load_module(args.fp_path);

  // 顶点脚手架需要知道纹理尺寸才能算半像素偏移
  struct SpecData { float w, h; } spec_data{float(args.width), float(args.height)};
  VkSpecializationMapEntry spec_entries[2]{};
  spec_entries[0] = {0, offsetof(SpecData, w), sizeof(float)};
  spec_entries[1] = {1, offsetof(SpecData, h), sizeof(float)};
  VkSpecializationInfo spec_info{};
  spec_info.mapEntryCount = 2;
  spec_info.pMapEntries = spec_entries;
  spec_info.dataSize = sizeof(SpecData);
  spec_info.pData = &spec_data;

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert_mod;
  stages[0].pName = "main";
  stages[0].pSpecializationInfo = &spec_info;
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag_mod;
  stages[1].pName = "main";

  VkPipelineVertexInputStateCreateInfo vis{};
  vis.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  VkPipelineInputAssemblyStateCreateInfo ias{};
  ias.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0.0f, 0.0f, float(args.width), float(args.height), 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, {args.width, args.height}};
  VkPipelineViewportStateCreateInfo vps{};
  vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  vps.viewportCount = 1;
  vps.pViewports = &viewport;
  vps.scissorCount = 1;
  vps.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo rs{};
  rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  cba.blendEnable = VK_FALSE;
  VkPipelineColorBlendStateCreateInfo cbs{};
  cbs.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cbs.attachmentCount = 1;
  cbs.pAttachments = &cba;
  VkGraphicsPipelineCreateInfo gpci{};
  gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  gpci.stageCount = 2;
  gpci.pStages = stages;
  gpci.pVertexInputState = &vis;
  gpci.pInputAssemblyState = &ias;
  gpci.pViewportState = &vps;
  gpci.pRasterizationState = &rs;
  gpci.pMultisampleState = &ms;
  gpci.pColorBlendState = &cbs;
  gpci.layout = pipe_layout;
  gpci.renderPass = render_pass;
  gpci.subpass = 0;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult pr = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline);
  if (pr != VK_SUCCESS) {
    std::fprintf(stderr, "vkCreateGraphicsPipelines 失败: %d\n", int(pr));
    return 3;
  }
  std::printf("[pipeline] 创建成功（真实游戏片元 shader + 合成顶点）\n");

  // ── 命令缓冲 ────────────────────────────────────────────────────────
  VkCommandPoolCreateInfo cpci{};
  cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  cpci.queueFamilyIndex = qf_graphics;
  VkCommandPool cmd_pool = VK_NULL_HANDLE;
  if (vkCreateCommandPool(dev, &cpci, nullptr, &cmd_pool) != VK_SUCCESS) Die("vkCreateCommandPool");

  auto begin_cb = [&](VkCommandBuffer* out) {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = cmd_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(dev, &ai, out) != VK_SUCCESS) Die("alloc cb");
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(*out, &bi) != VK_SUCCESS) Die("begin cb");
  };
  auto submit_cb = [&](VkCommandBuffer cb) {
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) Die("end cb");
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    if (vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) Die("vkQueueSubmit");
    if (vkQueueWaitIdle(queue) != VK_SUCCESS) Die("vkQueueWaitIdle");
  };

  // 上传纹理 + 转布局
  {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    begin_cb(&cb);
    TransitionLayout(dev, cb, tex.img, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {tex_w, tex_h, 1};
    vkCmdCopyBufferToImage(cb, tex_stage.buf, tex.img,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    TransitionLayout(dev, cb, tex.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    submit_cb(cb);
    vkFreeCommandBuffers(dev, cmd_pool, 1, &cb);
  }

  // ── 绘制：走移植链的 VulkanCommandDispatcher ────────────────────────
  divaft::VulkanDispatchResources res;
  constexpr uint64_t kPipelineKey = 0x1001;
  res.pipelines[kPipelineKey] = {pipeline, pipe_layout, VK_PIPELINE_BIND_POINT_GRAPHICS};
  res.push_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

  // AuxData: xoffset/yoffset/xscale/yscale + buf_offsets
  std::vector<uint8_t> push(kPushBytes, 0);
  {
    float* f = reinterpret_cast<float*>(push.data());
    f[0] = 0.0f;   // xoffset
    f[1] = 0.0f;   // yoffset
    f[2] = 1.0f;   // xscale
    f[3] = 1.0f;   // yscale
  }

  divaft::VulkanCommandBuffer cmds;
#ifdef DIVAX_GNM
  if (args.gnm) {
    std::string err;
    if (!BuildGnmFrameCommands(args.contract, args.width, args.height, kPipelineKey, push, cmds,
                               args.dcb_out, &err)) {
      std::fprintf(stderr, "GNM 驱动构造命令失败: %s\n", err.c_str());
      return 7;
    }
    std::printf("[gnm] 绘制命令由 GNM 驱动的 PM4 包驱动（非手工构造）\n");
  } else
#endif
  {
    cmds.commands.push_back(divaft::VkCommand{.cmd = divaft::VkCmd::BindPipeline,
                                             .bind_point = divaft::kVkPipelineBindGraphics,
                                             .pipeline = kPipelineKey});
    divaft::VkCommand pc;
    pc.cmd = divaft::VkCmd::PushConstants;
    pc.data = push;
    cmds.commands.push_back(pc);
    divaft::VkCommand draw;
    draw.cmd = divaft::VkCmd::Draw;
    draw.vertex_count = 3;
    draw.instance_count = 1;
    cmds.commands.push_back(draw);
  }

  VkCommandBuffer cb = VK_NULL_HANDLE;
  begin_cb(&cb);
  VkClearValue clear{};
  clear.color = {{args.clear_r / 255.0f, args.clear_g / 255.0f, args.clear_b / 255.0f, 1.0f}};
  VkRenderPassBeginInfo rpbi{};
  rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rpbi.renderPass = render_pass;
  rpbi.framebuffer = fb;
  rpbi.renderArea = {{0, 0}, {args.width, args.height}};
  rpbi.clearValueCount = 1;
  rpbi.pClearValues = &clear;
  vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
  vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 0,
                          uint32_t(sets.size()), sets.data(), 0, nullptr);
  divaft::VulkanCommandDispatcher dispatcher(dev, cb, res);
  const char* err = nullptr;
  if (!dispatcher.Dispatch(cmds, &err)) {
    std::fprintf(stderr, "分派失败: %s\n", err ? err : "?");
    return 4;
  }
  std::printf("[dispatch] emitted=%zu skipped=%zu\n", dispatcher.stats().emitted,
              dispatcher.stats().skipped);
  vkCmdEndRenderPass(cb);

  VkBufferImageCopy copy{};
  copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  copy.imageSubresource.layerCount = 1;
  copy.imageExtent = {args.width, args.height, 1};
  vkCmdCopyImageToBuffer(cb, rt.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buf, 1, &copy);
  submit_cb(cb);
  vkFreeCommandBuffers(dev, cmd_pool, 1, &cb);

  // ── 回读 + 统计 + 写 PPM ────────────────────────────────────────────
  const uint8_t* px = static_cast<const uint8_t*>(MapBuffer(dev, readback));
  const size_t n_px = size_t(args.width) * args.height;
  std::vector<uint8_t> rgb(n_px * 3);
  std::map<uint32_t, uint32_t> hist;
  double sum[3] = {0, 0, 0};
  size_t non_clear = 0;
  const uint32_t clear_key = (uint32_t(args.clear_r) << 16) | (uint32_t(args.clear_g) << 8) |
                             uint32_t(args.clear_b);
  for (size_t i = 0; i < n_px; ++i) {
    const uint8_t r = px[i * 4 + 0], g = px[i * 4 + 1], b = px[i * 4 + 2];
    rgb[i * 3 + 0] = r;
    rgb[i * 3 + 1] = g;
    rgb[i * 3 + 2] = b;
    sum[0] += r; sum[1] += g; sum[2] += b;
    hist[(uint32_t(r) << 16) | (uint32_t(g) << 8) | b]++;
    if (((uint32_t(r) << 16) | (uint32_t(g) << 8) | b) != clear_key) ++non_clear;
  }
  vkUnmapMemory(dev, readback.mem);

  // 取覆盖像素最多的 5 种颜色
  std::vector<std::pair<uint32_t, uint32_t>> top(hist.begin(), hist.end());
  std::sort(top.begin(), top.end(),
            [](auto& a, auto& b) { return a.second > b.second; });

  std::printf("[frame] %ux%u 非清屏像素=%zu (%.1f%%) 唯一颜色=%zu\n", args.width, args.height,
              non_clear, 100.0 * double(non_clear) / double(n_px), hist.size());
  std::printf("[frame] 均值 RGB = (%.1f, %.1f, %.1f)\n", sum[0] / n_px, sum[1] / n_px,
              sum[2] / n_px);
  for (size_t i = 0; i < top.size() && i < 5; ++i) {
    const uint32_t k = top[i].first;
    std::printf("[frame]   颜色 #%02x%02x%02x 占比 %.1f%%\n", (k >> 16) & 0xFF, (k >> 8) & 0xFF,
                k & 0xFF, 100.0 * double(top[i].second) / double(n_px));
  }

  FILE* out = std::fopen(args.out_path.c_str(), "wb");
  if (!out) Die("写输出失败");
  std::fprintf(out, "P6\n%u %u\n255\n", args.width, args.height);
  std::fwrite(rgb.data(), 1, rgb.size(), out);
  std::fclose(out);
  std::printf("[frame] 已写出 %s\n", args.out_path.c_str());

  const bool rendered = non_clear > 0 && hist.size() > 1;
  std::printf("%s\n", rendered ? "FRAME_RENDER_PASS" : "FRAME_RENDER_EMPTY");
  return rendered ? 0 : 5;
}
