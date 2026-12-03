#include "vulkan_backend/gpu_tracer.h"

#include "pathtrace_spv.h"

#include <volk.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace vkbackend {

namespace {
constexpr uint32_t kBindings = 7; // 6 storage buffers + 1 uniform buffer

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};

struct Params { // std140, matches the shader's uniform block
    float camPos[4], lowerLeft[4], horizontal[4], vertical[4], lensR[4], lensU[4];
    float skyTop[4], skyBottom[4];
    uint32_t dims[4]; // width, height, max depth, aperture enabled
};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS)
        throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(int(r)) +
                                 ")");
}

void vec4(float* out, const rt::Vec3& v, float w = 0.0f) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}
float asFloatBits(uint32_t u) {
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}
} // namespace

struct GpuTracer::Impl {
    uint32_t width = 0, height = 0;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    std::string deviceName;
    VkPhysicalDeviceMemoryProperties memProps{};

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    Buffer buffers[kBindings]; // 0 accum, 1 nodes, 2 prims, 3 tris, 4 spheres, 5 mats, 6 params
    Params params{};
    int maxDepth = 8;
    uint32_t samples = 0;
    bool haveScene = false;

    ~Impl() {
        if (device) {
            vkDeviceWaitIdle(device);
            for (Buffer& b : buffers)
                destroyBuffer(b);
            if (fence)
                vkDestroyFence(device, fence, nullptr);
            if (commandPool)
                vkDestroyCommandPool(device, commandPool, nullptr);
            if (pool)
                vkDestroyDescriptorPool(device, pool, nullptr);
            if (pipeline)
                vkDestroyPipeline(device, pipeline, nullptr);
            if (pipelineLayout)
                vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (setLayout)
                vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance)
            vkDestroyInstance(instance, nullptr);
    }

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
        for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & want) == want)
                return i;
        throw std::runtime_error("no host-visible memory type");
    }

    void destroyBuffer(Buffer& b) {
        if (b.mapped)
            vkUnmapMemory(device, b.memory);
        if (b.buffer)
            vkDestroyBuffer(device, b.buffer, nullptr);
        if (b.memory)
            vkFreeMemory(device, b.memory, nullptr);
        b = Buffer{};
    }

    void createBuffer(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage) {
        size = std::max<VkDeviceSize>(size, 16);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device, &bi, nullptr, &b.buffer), "vkCreateBuffer");
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex =
            memoryType(req.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkAllocateMemory(device, &ai, nullptr, &b.memory), "vkAllocateMemory");
        check(vkBindBufferMemory(device, b.buffer, b.memory, 0), "vkBindBufferMemory");
        check(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped), "vkMapMemory");
        std::memset(b.mapped, 0, static_cast<size_t>(size));
        b.size = size;
    }

    void bind(uint32_t binding) {
        VkDescriptorBufferInfo info{buffers[binding].buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = binding;
        w.descriptorCount = 1;
        w.descriptorType =
            binding == 6 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &info;
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
    }

    void upload(uint32_t binding, const void* data, size_t bytes) {
        destroyBuffer(buffers[binding]);
        createBuffer(buffers[binding], bytes,
                     binding == 6 ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                                  : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        if (bytes)
            std::memcpy(buffers[binding].mapped, data, bytes);
        bind(binding);
    }

    void init() {
        check(volkInitialize(), "loading the Vulkan loader");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "AI-Fun GPU tracer";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app;
        check(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance");
        volkLoadInstance(instance);

        uint32_t n = 0;
        check(vkEnumeratePhysicalDevices(instance, &n, nullptr), "vkEnumeratePhysicalDevices");
        if (n == 0)
            throw std::runtime_error("no Vulkan devices");
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(instance, &n, devs.data());
        int best = -1;
        for (VkPhysicalDevice d : devs) {
            uint32_t qn = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
            std::vector<VkQueueFamilyProperties> fam(qn);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, fam.data());
            for (uint32_t q = 0; q < qn; ++q) {
                if (!(fam[q].queueFlags & VK_QUEUE_COMPUTE_BIT))
                    continue;
                VkPhysicalDeviceProperties props;
                vkGetPhysicalDeviceProperties(d, &props);
                const int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                                  : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                                                                                               : 1;
                if (score > best) {
                    best = score;
                    physical = d;
                    family = q;
                    deviceName = props.deviceName;
                }
                break;
            }
        }
        if (!physical)
            throw std::runtime_error("no device with a compute queue");
        vkGetPhysicalDeviceMemoryProperties(physical, &memProps);

        const float prio = 1.0f;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueFamilyIndex = family;
        qi.queueCount = 1;
        qi.pQueuePriorities = &prio;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.queueCreateInfoCount = 1;
        di.pQueueCreateInfos = &qi;
        check(vkCreateDevice(physical, &di, nullptr, &device), "vkCreateDevice");
        volkLoadDevice(device);
        vkGetDeviceQueue(device, family, 0, &queue);

        VkDescriptorSetLayoutBinding lb[kBindings];
        for (uint32_t i = 0; i < kBindings; ++i) {
            lb[i] = {};
            lb[i].binding = i;
            lb[i].descriptorType =
                i == 6 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            lb[i].descriptorCount = 1;
            lb[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = kBindings;
        sl.pBindings = lb;
        check(vkCreateDescriptorSetLayout(device, &sl, nullptr, &setLayout),
              "descriptor set layout");
        VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &setLayout;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &pc;
        check(vkCreatePipelineLayout(device, &pl, nullptr, &pipelineLayout), "pipeline layout");

        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = sizeof(kPathTraceSpv);
        mi.pCode = kPathTraceSpv;
        VkShaderModule module;
        check(vkCreateShaderModule(device, &mi, nullptr, &module), "shader module");
        VkComputePipelineCreateInfo pi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    nullptr,
                    0,
                    VK_SHADER_STAGE_COMPUTE_BIT,
                    module,
                    "main",
                    nullptr};
        pi.layout = pipelineLayout;
        const VkResult pr =
            vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &pipeline);
        vkDestroyShaderModule(device, module, nullptr);
        check(pr, "compute pipeline");

        VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6},
                                         {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 1;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(device, &dp, nullptr, &pool), "descriptor pool");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = pool;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &setLayout;
        check(vkAllocateDescriptorSets(device, &da, &set), "descriptor set");

        VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        cp.queueFamilyIndex = family;
        cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(device, &cp, nullptr, &commandPool), "command pool");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device, &fi, nullptr, &fence), "fence");

        createBuffer(buffers[0], VkDeviceSize(width) * height * 16,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        bind(0);
        for (uint32_t b = 1; b <= 5; ++b) { // empty placeholders until a scene is set
            createBuffer(buffers[b], 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            bind(b);
        }
        params.dims[0] = width;
        params.dims[1] = height;
        params.dims[2] = static_cast<uint32_t>(maxDepth);
        createBuffer(buffers[6], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        bind(6);
        syncParams();
    }

    void syncParams() { std::memcpy(buffers[6].mapped, &params, sizeof params); }
    void resetAccumulation() {
        std::memset(buffers[0].mapped, 0, static_cast<size_t>(buffers[0].size));
        samples = 0;
    }
};

GpuTracer::GpuTracer() : m_impl(std::make_unique<Impl>()) {}
GpuTracer::~GpuTracer() = default;

std::unique_ptr<GpuTracer> GpuTracer::create(uint32_t width, uint32_t height, std::string& error) {
    std::unique_ptr<GpuTracer> t(new GpuTracer());
    t->m_impl->width = std::max(1u, width);
    t->m_impl->height = std::max(1u, height);
    try {
        t->m_impl->init();
    } catch (const std::exception& e) {
        error = e.what();
        return nullptr;
    }
    return t;
}

const std::string& GpuTracer::deviceName() const {
    return m_impl->deviceName;
}

void GpuTracer::setMaxDepth(int depth) {
    m_impl->maxDepth = std::max(1, depth);
    m_impl->params.dims[2] = static_cast<uint32_t>(m_impl->maxDepth);
    m_impl->syncParams();
    m_impl->resetAccumulation();
}

void GpuTracer::setScene(const rt::Scene& scene) {
    Impl& s = *m_impl;
    std::vector<uint32_t> nodes, prims;
    scene.exportBvh(nodes, prims);
    s.upload(1, nodes.data(), nodes.size() * 4);
    s.upload(2, prims.data(), prims.size() * 4);

    std::vector<float> tris;
    for (const rt::Triangle& t : scene.triangles()) {
        const float v0[4] = {t.v0.x, t.v0.y, t.v0.z,
                             asFloatBits(static_cast<uint32_t>(t.material))};
        const float v1[4] = {t.v1.x, t.v1.y, t.v1.z, 0.0f};
        const float v2[4] = {t.v2.x, t.v2.y, t.v2.z, 0.0f};
        tris.insert(tris.end(), v0, v0 + 4);
        tris.insert(tris.end(), v1, v1 + 4);
        tris.insert(tris.end(), v2, v2 + 4);
    }
    s.upload(3, tris.data(), tris.size() * 4);

    std::vector<float> spheres;
    for (const rt::Sphere& sp : scene.spheres()) {
        const float a[4] = {sp.center.x, sp.center.y, sp.center.z, sp.radius};
        const float b[4] = {asFloatBits(static_cast<uint32_t>(sp.material)), 0, 0, 0};
        spheres.insert(spheres.end(), a, a + 4);
        spheres.insert(spheres.end(), b, b + 4);
    }
    s.upload(4, spheres.data(), spheres.size() * 4);

    std::vector<float> mats;
    for (const rt::Material& m : scene.materials()) {
        const float a[4] = {m.albedo.x, m.albedo.y, m.albedo.z,
                            asFloatBits(static_cast<uint32_t>(m.type))};
        const float b[4] = {m.emission.x, m.emission.y, m.emission.z, m.roughness};
        const float c[4] = {m.ior, 0, 0, 0};
        mats.insert(mats.end(), a, a + 4);
        mats.insert(mats.end(), b, b + 4);
        mats.insert(mats.end(), c, c + 4);
    }
    s.upload(5, mats.data(), mats.size() * 4);

    vec4(s.params.skyTop, scene.skyTop, scene.skyIntensity);
    vec4(s.params.skyBottom, scene.skyBottom);
    s.syncParams();
    s.haveScene = true;
    s.resetAccumulation();
}

void GpuTracer::setCamera(const rt::Camera& cam) {
    Impl& s = *m_impl;
    // Same construction as rt::Camera::getRay.
    const float aspect = static_cast<float>(s.width) / static_cast<float>(s.height);
    const float halfH = std::tan(cam.verticalFovDegrees * 3.14159265358979f / 180.0f * 0.5f);
    const float halfW = aspect * halfH;
    const rt::Vec3 w = rt::normalize(cam.position - cam.target);
    const rt::Vec3 right = rt::normalize(rt::cross(cam.up, w));
    const rt::Vec3 up = rt::cross(w, right);
    const rt::Vec3 horizontal = right * (2.0f * halfW * cam.focusDistance);
    const rt::Vec3 vertical = up * (2.0f * halfH * cam.focusDistance);
    const rt::Vec3 lowerLeft =
        cam.position - horizontal * 0.5f - vertical * 0.5f - w * cam.focusDistance;
    vec4(s.params.camPos, cam.position);
    vec4(s.params.lowerLeft, lowerLeft);
    vec4(s.params.horizontal, horizontal);
    vec4(s.params.vertical, vertical);
    vec4(s.params.lensR, right * (cam.aperture * 0.5f));
    vec4(s.params.lensU, up * (cam.aperture * 0.5f));
    s.params.dims[3] = cam.aperture > 0.0f ? 1u : 0u;
    s.syncParams();
    s.resetAccumulation();
}

bool GpuTracer::render(uint32_t samples) {
    Impl& s = *m_impl;
    if (!s.haveScene || samples == 0)
        return false;
    try {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = s.commandPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd;
        check(vkAllocateCommandBuffers(s.device, &ai, &cmd), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipelineLayout, 0, 1, &s.set,
                                0, nullptr);
        for (uint32_t i = 0; i < samples; ++i) {
            const uint32_t index = s.samples + i;
            vkCmdPushConstants(cmd, s.pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &index);
            vkCmdDispatch(cmd, (s.width + 7) / 8, (s.height + 7) / 8, 1);
            VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0,
                                 nullptr);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host, 0, nullptr, 0, nullptr);
        check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        check(vkResetFences(s.device, 1, &s.fence), "vkResetFences");
        check(vkQueueSubmit(s.queue, 1, &si, s.fence), "vkQueueSubmit");
        check(vkWaitForFences(s.device, 1, &s.fence, VK_TRUE, ~0ull), "vkWaitForFences");
        vkFreeCommandBuffers(s.device, s.commandPool, 1, &cmd);
    } catch (const std::exception&) {
        return false;
    }
    s.samples += samples;
    return true;
}

uint32_t GpuTracer::sampleCount() const {
    return m_impl->samples;
}

void GpuTracer::readback(std::vector<float>& rgb) const {
    const Impl& s = *m_impl;
    const size_t n = static_cast<size_t>(s.width) * s.height;
    rgb.assign(n * 3, 0.0f);
    const float* acc = static_cast<const float*>(s.buffers[0].mapped);
    for (size_t i = 0; i < n; ++i) {
        const float cnt = std::max(1.0f, acc[i * 4 + 3]);
        for (int c = 0; c < 3; ++c)
            rgb[i * 3 + c] = acc[i * 4 + c] / cnt;
    }
}

} // namespace vkbackend
