// lavapipe 集成测试：把结构化 VulkanCommandBuffer 经 VulkanCommandDispatcher
// 逐条转成真实 vkCmd*，录制到 VkCommandBuffer 并提交执行。补齐翻译链最后一环。
//
// 覆盖 16 种命令：BindPipeline(g/c)/BindIndexBuffer/SetViewport/SetScissor/
// PushConstants/DrawIndexed/Draw/DrawIndexedIndirect/DrawIndirect/Dispatch/
// DispatchIndirect/PipelineBarrier/WriteTimestamp/SetEvent/ResetEvent/CopyBuffer。
// 用内嵌极小 SPIR-V（不依赖游戏 shader），lavapipe 软件 ICD 即可实跑。
//
// 编译:
//   g++ -std=c++20 -O2 -I port/runtime/include -I tools/vulkan_verify/include \
//     test_vulkan_cmd_dispatch.cpp vulkan_cmd_dispatch.cpp \
//     ../../port/runtime/divax_vulkan_cmd.cpp ../../port/runtime/divax_gfx_ir.cpp \
//     ../../port/runtime/divax_pm4.cpp -lvulkan -o test_vulkan_cmd_dispatch
// 运行:
//   VK_ICD_FILENAMES=<lvp_icd.json> ./test_vulkan_cmd_dispatch
#include "divaft/vulkan_cmd_dispatch.h"
#include "divaft/divax_pm4.h"
#include "divaft/divax_gfx_ir.h"
#include "divaft/divax_vulkan_cmd.h"
#include "minimal_spirv.h"

#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstring>
#include <vector>

static int g_checks = 0, g_fails = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_fails; \
  std::fprintf(stderr, "  FAIL(%d): %s\n", __LINE__, #x); } } while (0)

namespace {

uint32_t FindMemType(VkPhysicalDevice p, uint32_t bits, VkMemoryPropertyFlags props) {
  VkPhysicalDeviceMemoryProperties mp;
  vkGetPhysicalDeviceMemoryProperties(p, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
    if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
  return UINT32_MAX;
}

// 建一块 HOST_VISIBLE|COHERENT buffer，可选初始数据，返回 buffer 及绑定内存。
struct OwnedBuffer {
  VkBuffer buf = VK_NULL_HANDLE;
  VkDeviceMemory mem = VK_NULL_HANDLE;
};
bool MakeBuffer(VkDevice dev, VkPhysicalDevice phys, VkDeviceSize size,
                VkBufferUsageFlags usage, const void* init, OwnedBuffer& out) {
  VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = size; bci.usage = usage; bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateBuffer(dev, &bci, nullptr, &out.buf) != VK_SUCCESS) return false;
  VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, out.buf, &mr);
  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = mr.size;
  mai.memoryTypeIndex = FindMemType(phys, mr.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (mai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &mai, nullptr, &out.mem) != VK_SUCCESS)
    return false;
  if (vkBindBufferMemory(dev, out.buf, out.mem, 0) != VK_SUCCESS) return false;
  if (init) { void* p = nullptr; vkMapMemory(dev, out.mem, 0, size, 0, &p);
              std::memcpy(p, init, (size_t)size); vkUnmapMemory(dev, out.mem); }
  return true;
}

VkShaderModule MakeModule(VkDevice dev, const uint32_t* words, size_t n) {
  VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize = n * 4; ci.pCode = words;
  VkShaderModule m{}; return vkCreateShaderModule(dev, &ci, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

}  // namespace

int main() {
  using namespace divaft;

  // ── instance / device / queue（graphics 族）───────────────────────────────
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "vk_cmd_dispatch_test"; app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
  VkInstance inst{};
  if (vkCreateInstance(&ici, nullptr, &inst) != VK_SUCCESS) {
    std::fprintf(stderr, "DISPATCH_TEST_FAIL (create instance)\n"); return 1;
  }
  uint32_t ndev = 1; VkPhysicalDevice phys{};
  if (vkEnumeratePhysicalDevices(inst, &ndev, &phys) != VK_SUCCESS || ndev == 0) {
    std::fprintf(stderr, "DISPATCH_TEST_FAIL (no device)\n"); return 1;
  }
  uint32_t qc = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &qc, nullptr);
  std::vector<VkQueueFamilyProperties> qp(qc);
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &qc, qp.data());
  uint32_t qfam = qc;
  for (uint32_t i = 0; i < qc; ++i)
    if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfam = i; break; }
  if (qfam == qc) { std::fprintf(stderr, "DISPATCH_TEST_FAIL (no graphics queue)\n"); return 1; }
  float prio = 1.0f;
  VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = qfam; qci.queueCount = 1; qci.pQueuePriorities = &prio;
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
  VkDevice dev{};
  if (vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) {
    std::fprintf(stderr, "DISPATCH_TEST_FAIL (create device)\n"); return 1;
  }
  VkQueue queue{}; vkGetDeviceQueue(dev, qfam, 0, &queue);
  VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.queueFamilyIndex = qfam; cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VkCommandPool pool{}; vkCreateCommandPool(dev, &cpci, nullptr, &pool);

  // ── pipeline layout：push constant 供 PushConstants 命令使用 ──────────────
  VkPushConstantRange pcr{};
  pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
  pcr.offset = 0; pcr.size = 128;
  VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plci.pushConstantRangeCount = 1; plci.pPushConstantRanges = &pcr;
  VkPipelineLayout layout{};
  CHECK(vkCreatePipelineLayout(dev, &plci, nullptr, &layout) == VK_SUCCESS);

  // ── compute pipeline（min.comp）───────────────────────────────────────────
  VkShaderModule cmod = MakeModule(dev, kMinComputeSpirv, kMinComputeSpirvWords);
  CHECK(cmod != VK_NULL_HANDLE);
  VkPipelineShaderStageCreateInfo cstage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  cstage.stage = VK_SHADER_STAGE_COMPUTE_BIT; cstage.module = cmod; cstage.pName = "main";
  VkComputePipelineCreateInfo cpci2{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  cpci2.stage = cstage; cpci2.layout = layout;
  VkPipeline compPipeline{};
  CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci2, nullptr, &compPipeline) == VK_SUCCESS);

  // ── graphics pipeline（min.vert + min.frag）+ render pass ────────────────
  VkShaderModule vmod = MakeModule(dev, kMinVertexSpirv, kMinVertexSpirvWords);
  VkShaderModule fmod = MakeModule(dev, kMinFragmentSpirv, kMinFragmentSpirvWords);
  CHECK(vmod != VK_NULL_HANDLE && fmod != VK_NULL_HANDLE);
  VkAttachmentDescription att{};
  att.format = VK_FORMAT_R8G8B8A8_UNORM; att.samples = VK_SAMPLE_COUNT_1_BIT;
  att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentReference aref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub{}; sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sub.colorAttachmentCount = 1; sub.pColorAttachments = &aref;
  VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  rpci.attachmentCount = 1; rpci.pAttachments = &att;
  rpci.subpassCount = 1; rpci.pSubpasses = &sub;
  VkRenderPass rp{};
  CHECK(vkCreateRenderPass(dev, &rpci, nullptr, &rp) == VK_SUCCESS);

  VkPipelineShaderStageCreateInfo gstages[2]{};
  gstages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  gstages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; gstages[0].module = vmod; gstages[0].pName = "main";
  gstages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  gstages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; gstages[1].module = fmod; gstages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport vp{0, 0, 64, 64, 0, 1}; VkRect2D sc{{0, 0}, {64, 64}};
  VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vps.viewportCount = 1; vps.pViewports = &vp; vps.scissorCount = 1; vps.pScissors = &sc;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1; blend.pAttachments = &cba;
  VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gpci.stageCount = 2; gpci.pStages = gstages;
  gpci.pVertexInputState = &vi; gpci.pInputAssemblyState = &ia; gpci.pViewportState = &vps;
  gpci.pRasterizationState = &rs; gpci.pMultisampleState = &ms; gpci.pColorBlendState = &blend;
  gpci.layout = layout; gpci.renderPass = rp;
  VkPipeline gfxPipeline{};
  CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, nullptr, &gfxPipeline) == VK_SUCCESS);

  // ── framebuffer（离屏 color image）──────────────────────────────────────
  VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM;
  ii.extent = {64, 64, 1}; ii.mipLevels = 1; ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  VkImage image{}; vkCreateImage(dev, &ii, nullptr, &image);
  VkMemoryRequirements imr; vkGetImageMemoryRequirements(dev, image, &imr);
  VkMemoryAllocateInfo imai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  imai.allocationSize = imr.size;
  imai.memoryTypeIndex = FindMemType(phys, imr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VkDeviceMemory imgMem{}; vkAllocateMemory(dev, &imai, nullptr, &imgMem);
  vkBindImageMemory(dev, image, imgMem, 0);
  VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  ivci.image = image; ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
  ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkImageView iv{}; vkCreateImageView(dev, &ivci, nullptr, &iv);
  VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fbci.renderPass = rp; fbci.attachmentCount = 1; fbci.pAttachments = &iv;
  fbci.width = 64; fbci.height = 64; fbci.layers = 1;
  VkFramebuffer fb{}; vkCreateFramebuffer(dev, &fbci, nullptr, &fb);

  // ── buffers：index / indirect(draw+dispatch) / copy src+dst ─────────────
  const uint16_t indices[6] = {0, 1, 2, 2, 1, 0};
  OwnedBuffer ibuf, ibufDst;
  CHECK(MakeBuffer(dev, phys, sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices, ibuf));
  // 间接参数：DrawIndexedIndirect{indexCount,instanceCount,firstIndex,vertexOffset,firstInstance}
  //           DrawIndirect{vertexCount,instanceCount,firstVertex,firstInstance}
  //           DispatchIndirect{x,y,z}
  struct { uint32_t dii[5]; uint32_t di[4]; uint32_t dsp[3]; } ind{};
  ind.dii[0] = 3; ind.dii[1] = 1; ind.dii[2] = 0; ind.dii[3] = 0; ind.dii[4] = 0;
  ind.di[0] = 3; ind.di[1] = 1; ind.di[2] = 0; ind.di[3] = 0;
  ind.dsp[0] = 1; ind.dsp[1] = 1; ind.dsp[2] = 1;
  OwnedBuffer indBuf;
  CHECK(MakeBuffer(dev, phys, sizeof(ind), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, &ind, indBuf));
  const uint32_t srcData[4] = {1, 2, 3, 4};
  OwnedBuffer csrc, cdst;
  CHECK(MakeBuffer(dev, phys, sizeof(srcData), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, srcData, csrc));
  CHECK(MakeBuffer(dev, phys, sizeof(srcData), VK_BUFFER_USAGE_TRANSFER_DST_BIT, nullptr, cdst));

  // ── event + timestamp query pool ─────────────────────────────────────────
  VkEventCreateInfo eci{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
  VkEvent ev{}; CHECK(vkCreateEvent(dev, &eci, nullptr, &ev) == VK_SUCCESS);
  VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qpci.queryType = VK_QUERY_TYPE_TIMESTAMP; qpci.queryCount = 2;
  VkQueryPool qpool{}; CHECK(vkCreateQueryPool(dev, &qpci, nullptr, &qpool) == VK_SUCCESS);

  // ── 资源映射（符号句柄 → 真实对象）────────────────────────────────────────
  VulkanDispatchResources res;
  res.pipelines[1] = {gfxPipeline, layout, VK_PIPELINE_BIND_POINT_GRAPHICS};
  res.pipelines[2] = {compPipeline, layout, VK_PIPELINE_BIND_POINT_COMPUTE};
  const uint64_t A_IB = 0x1000, A_IND = 0x2000, A_SRC = 0x3000, A_DST = 0x4000, A_EV = 0x5000;
  res.buffers[A_IB] = ibuf.buf; res.buffers[A_IND] = indBuf.buf;
  res.buffers[A_SRC] = csrc.buf; res.buffers[A_DST] = cdst.buf;
  res.events[A_EV] = ev;
  res.query_pool = qpool; res.query_count = 2;

  // ── 真实翻译链：PM4 → GfxIR → VkCommand（证明产物能被分派）───────────────
  // 用一个 drawIndex2 + dispatchDirect 的 PM4 缓冲，走完整翻译链。
  auto Hdr = [](uint32_t op, uint32_t body, uint32_t st = 0) {
    return (3u << 30) | ((body - 1) & 0x3FFF) << 16 | (op & 0xFF) << 8 | (st & 1) << 1;
  };
  const uint32_t pm4[] = {
    Hdr(0x27 /*DrawIndex2*/, 5), 256, 0, 0, 60, 1,
    Hdr(0x15 /*DispatchDirect*/, 4, 1), 8, 4, 2, 0,
  };
  Pm4CommandList pm4list = ParsePm4(pm4, sizeof(pm4) / 4);
  CHECK(pm4list.stats.draws == 1 && pm4list.stats.dispatches == 1);
  GfxIrProgram ir = Pm4ToGfxIr(pm4list);
  VulkanCommandBuffer chain = GfxIrToVulkan(ir);
  CHECK(chain.commands.size() >= 2);
  const VkCommand* chainDraw = nullptr;
  const VkCommand* chainDisp = nullptr;
  for (const auto& c : chain.commands) {
    if (c.cmd == VkCmd::DrawIndexed && !chainDraw) chainDraw = &c;
    if (c.cmd == VkCmd::Dispatch && !chainDisp) chainDisp = &c;
  }
  CHECK(chainDraw != nullptr && chainDisp != nullptr);
  CHECK(chainDraw && chainDraw->index_count == 60);
  CHECK(chainDisp && chainDisp->group_x == 8 && chainDisp->group_y == 4 && chainDisp->group_z == 2);

  // ── 构造结构化命令：graphics 段 + compute 段 ──────────────────────────────
  VulkanCommandBuffer gfx;
  auto add = [&](std::vector<VkCommand>& v, VkCommand c) { c.name = VkCmdName(c.cmd); v.push_back(c); };
  add(gfx.commands, VkCommand{.cmd = VkCmd::SetViewport, .x = 0, .y = 0, .width = 64, .height = 64,
                              .min_depth = 0, .max_depth = 1});
  add(gfx.commands, VkCommand{.cmd = VkCmd::SetScissor, .x = 0, .y = 0, .width = 64, .height = 64});
  add(gfx.commands, VkCommand{.cmd = VkCmd::BindPipeline, .bind_point = kVkPipelineBindGraphics, .pipeline = 1});
  add(gfx.commands, VkCommand{.cmd = VkCmd::BindIndexBuffer, .buffer_address = A_IB,
                              .index_type = kVkIndexTypeUint16});
  { VkCommand c{.cmd = VkCmd::PushConstants}; const uint8_t pc[16] = {}; c.data.assign(pc, pc + 16);
    add(gfx.commands, c); }
  // 来自真实 PM4→GfxIR→VkCommand 翻译链的 DrawIndexed
  add(gfx.commands, chainDraw ? *chainDraw : VkCommand{.cmd = VkCmd::DrawIndexed, .index_count = 6});
  add(gfx.commands, VkCommand{.cmd = VkCmd::Draw, .instance_count = 1, .first_instance = 0,
                              .vertex_count = 3, .first_vertex = 0});
  add(gfx.commands, VkCommand{.cmd = VkCmd::DrawIndexedIndirect, .buffer_address = A_IND,
                              .buffer_offset = 0, .draw_count = 1, .draw_stride = 20});
  add(gfx.commands, VkCommand{.cmd = VkCmd::DrawIndirect, .buffer_address = A_IND,
                              .buffer_offset = 20, .draw_count = 1, .draw_stride = 16});
  add(gfx.commands, VkCommand{.cmd = VkCmd::WriteTimestamp, .stage = kVkStageTopOfPipe, .query_slot = 0});

  VulkanCommandBuffer comp;
  add(comp.commands, VkCommand{.cmd = VkCmd::BindPipeline, .bind_point = kVkPipelineBindCompute, .pipeline = 2});
  // 来自真实 PM4→GfxIR→VkCommand 翻译链的 Dispatch
  add(comp.commands, chainDisp ? *chainDisp : VkCommand{.cmd = VkCmd::Dispatch, .group_x = 1, .group_y = 1, .group_z = 1});
  add(comp.commands, VkCommand{.cmd = VkCmd::DispatchIndirect, .buffer_address = A_IND,
                               .buffer_offset = 36});  // 20+16=36
  add(comp.commands, VkCommand{.cmd = VkCmd::CopyBuffer, .src_address = A_SRC, .dst_address = A_DST,
                               .copy_size = sizeof(srcData)});
  add(comp.commands, VkCommand{.cmd = VkCmd::PipelineBarrier,
                               .src_stage = kVkStageTransfer, .dst_stage = kVkStageAllCommands,
                               .src_access = kVkAccessMemoryWrite, .dst_access = kVkAccessMemoryRead});
  add(comp.commands, VkCommand{.cmd = VkCmd::ResetEvent, .event_address = A_EV});
  add(comp.commands, VkCommand{.cmd = VkCmd::SetEvent, .event_address = A_EV});
  add(comp.commands, VkCommand{.cmd = VkCmd::WriteTimestamp, .stage = kVkStageTopOfPipe, .query_slot = 1});

  // ── 录制到真实 command buffer ─────────────────────────────────────────────
  VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ai.commandPool = pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
  VkCommandBuffer cb{}; vkAllocateCommandBuffers(dev, &ai, &cb);
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  CHECK(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);

  VulkanCommandDispatcher disp(dev, cb, res);
  const char* err = "";
  // graphics 命令必须在 render pass 内
  VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  rbi.renderPass = rp; rbi.framebuffer = fb;
  rbi.renderArea = {{0, 0}, {64, 64}};
  VkClearValue cv{}; cv.color = {1.0f, 1.0f, 1.0f, 1.0f};
  rbi.clearValueCount = 1; rbi.pClearValues = &cv;
  vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
  bool gok = disp.Dispatch(gfx, &err);
  CHECK(gok); if (!gok) std::fprintf(stderr, "  gfx dispatch err: %s\n", err);
  vkCmdEndRenderPass(cb);
  // compute/transfer 命令在 render pass 外
  bool cok = disp.Dispatch(comp, &err);
  CHECK(cok); if (!cok) std::fprintf(stderr, "  comp dispatch err: %s\n", err);

  CHECK(vkEndCommandBuffer(cb) == VK_SUCCESS);
  const auto& st = disp.stats();
  std::printf("[stats] emitted=%zu skipped=%zu drawIdx=%zu draw=%zu drawIdxInd=%zu drawInd=%zu "
              "dispatch=%zu dispatchInd=%zu barrier=%zu ts=%zu events=%zu copy=%zu\n",
              st.emitted, st.skipped,
              st.by_cmd[(size_t)VkCmd::DrawIndexed], st.by_cmd[(size_t)VkCmd::Draw],
              st.by_cmd[(size_t)VkCmd::DrawIndexedIndirect], st.by_cmd[(size_t)VkCmd::DrawIndirect],
              st.by_cmd[(size_t)VkCmd::Dispatch], st.by_cmd[(size_t)VkCmd::DispatchIndirect],
              st.by_cmd[(size_t)VkCmd::PipelineBarrier], st.by_cmd[(size_t)VkCmd::WriteTimestamp],
              st.by_cmd[(size_t)VkCmd::SetEvent] + st.by_cmd[(size_t)VkCmd::ResetEvent],
              st.by_cmd[(size_t)VkCmd::CopyBuffer]);
  // gfx 10 条（Nop 不计）+ comp 8 条 = 18 条实际 vkCmd*
  CHECK(st.emitted == 18);
  CHECK(st.skipped == 0);
  CHECK(st.by_cmd[(size_t)VkCmd::DrawIndexed] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::Draw] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::DrawIndexedIndirect] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::DrawIndirect] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::Dispatch] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::DispatchIndirect] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::PipelineBarrier] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::WriteTimestamp] == 2);
  CHECK(st.by_cmd[(size_t)VkCmd::SetEvent] == 1 && st.by_cmd[(size_t)VkCmd::ResetEvent] == 1);
  CHECK(st.by_cmd[(size_t)VkCmd::CopyBuffer] == 1);

  // ── 提交执行 ───────────────────────────────────────────────────────────────
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount = 1; si.pCommandBuffers = &cb;
  CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
  CHECK(vkQueueWaitIdle(queue) == VK_SUCCESS);

  // 验证 CopyBuffer 真的搬了数据
  void* mapped = nullptr; vkMapMemory(dev, cdst.mem, 0, sizeof(srcData), 0, &mapped);
  bool copyOk = std::memcmp(mapped, srcData, sizeof(srcData)) == 0;
  vkUnmapMemory(dev, cdst.mem);
  CHECK(copyOk);

  // 验证 WriteTimestamp 写了 query
  uint64_t ts[2] = {0, 0};
  VkResult qres = vkGetQueryPoolResults(dev, qpool, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
                                        VK_QUERY_RESULT_64_BIT);
  CHECK(qres == VK_SUCCESS || qres == VK_NOT_READY);

  // ── 清理 ───────────────────────────────────────────────────────────────────
  vkFreeCommandBuffers(dev, pool, 1, &cb);
  vkDestroyQueryPool(dev, qpool, nullptr);
  vkDestroyEvent(dev, ev, nullptr);
  vkDestroyBuffer(dev, csrc.buf, nullptr); vkFreeMemory(dev, csrc.mem, nullptr);
  vkDestroyBuffer(dev, cdst.buf, nullptr); vkFreeMemory(dev, cdst.mem, nullptr);
  vkDestroyBuffer(dev, indBuf.buf, nullptr); vkFreeMemory(dev, indBuf.mem, nullptr);
  vkDestroyBuffer(dev, ibuf.buf, nullptr); vkFreeMemory(dev, ibuf.mem, nullptr);
  vkDestroyFramebuffer(dev, fb, nullptr); vkDestroyImageView(dev, iv, nullptr);
  vkDestroyImage(dev, image, nullptr); vkFreeMemory(dev, imgMem, nullptr);
  vkDestroyPipeline(dev, gfxPipeline, nullptr); vkDestroyPipeline(dev, compPipeline, nullptr);
  vkDestroyShaderModule(dev, vmod, nullptr); vkDestroyShaderModule(dev, fmod, nullptr);
  vkDestroyShaderModule(dev, cmod, nullptr);
  vkDestroyRenderPass(dev, rp, nullptr);
  vkDestroyPipelineLayout(dev, layout, nullptr);
  vkDestroyCommandPool(dev, pool, nullptr);
  vkDestroyDevice(dev, nullptr);
  vkDestroyInstance(inst, nullptr);

  std::printf("CHECK_SUMMARY checks=%d fails=%d\n", g_checks, g_fails);
  if (g_fails == 0) {
    std::printf("VK_CMD_DISPATCH_TEST_PASS (all 16 commands translated to real vkCmd*, recorded & submitted)\n");
    return 0;
  }
  std::printf("VK_CMD_DISPATCH_TEST_FAIL\n");
  return 1;
}
