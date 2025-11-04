#include "Renderer.hpp"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <random>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace pcengine {

static std::vector<char> readShaderFile(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return {};
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<char> data(static_cast<size_t>(len));
    if (len > 0) {
        fread(data.data(), 1, data.size(), f);
    }
    fclose(f);
    return data;
}

bool Renderer::createRainResources() {
    printf("createRainResources: starting (rainEnabled_=%d)\n", rainEnabled_);
    if (!rainEnabled_) {
        return true;
    }

    destroyRainResources();

    auto& r = rain_;
    printf("createRainResources: creating particle buffers (count=%u)\n", r.particleCount);

    // Create ping-pong particle buffers as host-visible to ensure initialization data is uploaded
    const VkDeviceSize particleBufferSize = sizeof(RainParticle) * r.particleCount;
    if (!createBuffer(r.particleBufferA, particleBufferSize,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }
    if (!createBuffer(r.particleBufferB, particleBufferSize,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }

    // Create uniform buffers
    // Buffer size: 5 vec4s = 20 floats (volumeSize, cameraPos, prevCameraPos, gravityWind, dragNoise)
    if (!createBuffer(r.paramsBuffer, sizeof(float) * 20,
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }
    // Render params: mat4 (16) + mat4 (16) + vec4 (4) + vec4 (4) + vec4 (4) + vec4 (4) = 48 floats
    if (!createBuffer(r.renderParamsBuffer, sizeof(float) * 48,
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }
    // Buffer size: mat4 (16 floats) + 4 vec4s (16 floats) = 32 floats
    if (!createBuffer(r.sheetParamsBuffer, sizeof(float) * 32,
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }
    if (!createBuffer(r.fogParamsBuffer, sizeof(float) * 8,
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true)) {
        return false;
    }

    // Create compute descriptor set layout
    {
        VkDescriptorSetLayoutBinding bindings[4]{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        bindings[2].binding = 2;
        bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[2].descriptorCount = 1;
        bindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        bindings[3].binding = 3;
        bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[3].descriptorCount = 1;
        bindings[3].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 4;
        layoutInfo.pBindings = bindings;
        if (vkCreateDescriptorSetLayout(device_, &layoutInfo, nullptr, &r.computeDescriptorLayout) != VK_SUCCESS) {
            return false;
        }
    }

    // Create render descriptor set layout
    {
        VkDescriptorSetLayoutBinding bindings[3]{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 2;
        layoutInfo.pBindings = bindings;
        if (vkCreateDescriptorSetLayout(device_, &layoutInfo, nullptr, &r.renderDescriptorLayout) != VK_SUCCESS) {
            return false;
        }

        // Set 1: images (froxel density, depth, optional texture)
        VkDescriptorSetLayoutBinding imageBindings[3]{};
        imageBindings[0].binding = 0;
        imageBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBindings[0].descriptorCount = 1;
        imageBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        imageBindings[1].binding = 1;
        imageBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBindings[1].descriptorCount = 1;
        imageBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        imageBindings[2].binding = 2;
        imageBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        imageBindings[2].descriptorCount = 1;
        imageBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo imageLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        imageLayoutInfo.bindingCount = 3;
        imageLayoutInfo.pBindings = imageBindings;
        VkDescriptorSetLayout renderImageLayout = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(device_, &imageLayoutInfo, nullptr, &renderImageLayout) != VK_SUCCESS) {
            return false;
        }

        // Use separate layout for now; could combine later
        // For simplicity, we'll create descriptor sets manually in render pass
    }

    // Create descriptor pools
    {
        VkDescriptorPoolSize poolSizes[3]{};
        poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        poolSizes[0].descriptorCount = 1;
        poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSizes[1].descriptorCount = 2;
        poolSizes[2].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        poolSizes[2].descriptorCount = 1;

        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 3;
        poolInfo.pPoolSizes = poolSizes;
        if (vkCreateDescriptorPool(device_, &poolInfo, nullptr, &r.computeDescriptorPool) != VK_SUCCESS) {
            return false;
        }

        VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = r.computeDescriptorPool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &r.computeDescriptorLayout;
        if (vkAllocateDescriptorSets(device_, &allocInfo, &r.computeDescriptorSet) != VK_SUCCESS) {
            return false;
        }
    }

    // Update compute descriptor set
    {
        VkDescriptorBufferInfo paramsInfo{};
        paramsInfo.buffer = r.paramsBuffer.buffer;
        paramsInfo.offset = 0;
        paramsInfo.range = VK_WHOLE_SIZE;

        VkDescriptorBufferInfo inputInfo{};
        inputInfo.buffer = r.particleBufferA.buffer;
        inputInfo.offset = 0;
        inputInfo.range = VK_WHOLE_SIZE;

        VkDescriptorBufferInfo outputInfo{};
        outputInfo.buffer = r.particleBufferB.buffer;
        outputInfo.offset = 0;
        outputInfo.range = VK_WHOLE_SIZE;

        VkWriteDescriptorSet writes[3]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = r.computeDescriptorSet;
        writes[0].dstBinding = 0;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &paramsInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = r.computeDescriptorSet;
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].descriptorCount = 1;
        writes[1].pBufferInfo = &inputInfo;

        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = r.computeDescriptorSet;
        writes[2].dstBinding = 2;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[2].descriptorCount = 1;
        writes[2].pBufferInfo = &outputInfo;

        vkUpdateDescriptorSets(device_, 3, writes, 0, nullptr);
    }

    // Create compute pipeline
    {
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &r.computeDescriptorLayout;
        if (vkCreatePipelineLayout(device_, &layoutInfo, nullptr, &r.computePipelineLayout) != VK_SUCCESS) {
            return false;
        }

        std::string base = std::string(PC_ENGINE_SHADER_DIR);
        std::vector<char> code = readShaderFile(base + "/rain_simulate.comp.spv");
        if (code.empty()) {
            return false;
        }

        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = code.size();
        moduleInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device_, &moduleInfo, nullptr, &module) != VK_SUCCESS) {
            return false;
        }

        VkPipelineShaderStageCreateInfo stageInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stageInfo.module = module;
        stageInfo.pName = "main";

        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.stage = stageInfo;
        pipelineInfo.layout = r.computePipelineLayout;

        if (vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.simulatePipeline) != VK_SUCCESS) {
            vkDestroyShaderModule(device_, module, nullptr);
            return false;
        }
        vkDestroyShaderModule(device_, module, nullptr);
    }

    // Create fullscreen quad for rain particles
    {
        struct QuadVertex {
            float u, v;
        };
        QuadVertex quadVerts[] = {
            {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f},
            {0.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}
        };

        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = sizeof(quadVerts);
        bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &bufferInfo, nullptr, &r.quadVertexBuffer) != VK_SUCCESS) {
            return false;
        }

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, r.quadVertexBuffer, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(device_, &alloc, nullptr, &r.quadVertexMemory) != VK_SUCCESS) {
            vkDestroyBuffer(device_, r.quadVertexBuffer, nullptr);
            return false;
        }
        vkBindBufferMemory(device_, r.quadVertexBuffer, r.quadVertexMemory, 0);

        void* data = nullptr;
        vkMapMemory(device_, r.quadVertexMemory, 0, sizeof(quadVerts), 0, &data);
        std::memcpy(data, quadVerts, sizeof(quadVerts));
        vkUnmapMemory(device_, r.quadVertexMemory);
    }

    // Create rain sheet geometry (12 sheets)
    {
        struct SheetVertex {
            float x, y;
            float sheetIndex;
        };
        std::vector<SheetVertex> sheetVerts;
        for (int i = 0; i < 12; ++i) {
            // Two triangles per sheet
            sheetVerts.push_back({-1.0f, -1.0f, static_cast<float>(i)});
            sheetVerts.push_back({1.0f, -1.0f, static_cast<float>(i)});
            sheetVerts.push_back({1.0f, 1.0f, static_cast<float>(i)});
            sheetVerts.push_back({-1.0f, -1.0f, static_cast<float>(i)});
            sheetVerts.push_back({1.0f, 1.0f, static_cast<float>(i)});
            sheetVerts.push_back({-1.0f, 1.0f, static_cast<float>(i)});
        }

        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = sizeof(SheetVertex) * sheetVerts.size();
        bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &bufferInfo, nullptr, &r.sheetVertexBuffer) != VK_SUCCESS) {
            return false;
        }

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, r.sheetVertexBuffer, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(device_, &alloc, nullptr, &r.sheetVertexMemory) != VK_SUCCESS) {
            vkDestroyBuffer(device_, r.sheetVertexBuffer, nullptr);
            return false;
        }
        vkBindBufferMemory(device_, r.sheetVertexBuffer, r.sheetVertexMemory, 0);

        void* data = nullptr;
        vkMapMemory(device_, r.sheetVertexMemory, 0, bufferInfo.size, 0, &data);
        std::memcpy(data, sheetVerts.data(), bufferInfo.size);
        vkUnmapMemory(device_, r.sheetVertexMemory);

        r.sheetVertexCount = static_cast<uint32_t>(sheetVerts.size());
    }

    // Graphics pipelines will be created after HDR render pass is available
    // They'll be created in createRainGraphicsPipelines() which is called after HDR setup
    r.initialized = true;
    printf("createRainResources: initialized=true, calling initializeRainParticles()\n");
    initializeRainParticles();
    printf("createRainResources: complete\n");
    
    return true;
}

bool Renderer::loadRainTextures() {
    printf("loadRainTextures: starting\n");
    if (!rainEnabled_ || !rain_.initialized) {
        printf("loadRainTextures: skipped (enabled=%d, initialized=%d)\n", rainEnabled_, rain_.initialized);
        return true;
    }

    auto& r = rain_;
    printf("loadRainTextures: loading textures\n");
    fflush(stdout);

    // Load raindrop streak texture
    printf("loadRainTextures: loading raindrop_streak.png\n");
    fflush(stdout);
    if (!createTextureImage("assets/textures/rain/raindrop_streak.png", 
                           r.raindropStreakImage, r.raindropStreakMemory)) {
        printf("Warning: Failed to load raindrop_streak.png\n");
    } else {
        if (!createTextureImageView(r.raindropStreakImage, r.raindropStreakView)) {
            printf("Warning: Failed to create raindrop streak image view\n");
        }
    }

    // Load rain sheet tile texture
    printf("loadRainTextures: loading rain_sheet_tile.png\n");
    fflush(stdout);
    if (!createTextureImage("assets/textures/rain/rain_sheet_tile.png",
                           r.rainSheetTileImage, r.rainSheetTileMemory)) {
        printf("Warning: Failed to load rain_sheet_tile.png\n");
    } else {
        if (!createTextureImageView(r.rainSheetTileImage, r.rainSheetTileView)) {
            printf("Warning: Failed to create rain sheet tile image view\n");
        }
    }

    // Load blue noise texture
    if (!createTextureImage("assets/textures/rain/blue_noise_256.png",
                           r.blueNoiseImage, r.blueNoiseMemory)) {
        printf("Warning: Failed to load blue_noise_256.png\n");
    } else {
        if (!createTextureImageView(r.blueNoiseImage, r.blueNoiseView)) {
            printf("Warning: Failed to create blue noise image view\n");
        }
    }

    // Load splash sprite sheet
    if (!createTextureImage("assets/textures/rain/splash_sprite_sheet.png",
                           r.splashSpriteSheetImage, r.splashSpriteSheetMemory)) {
        printf("Warning: Failed to load splash_sprite_sheet.png\n");
    } else {
        if (!createTextureImageView(r.splashSpriteSheetImage, r.splashSpriteSheetView)) {
            printf("Warning: Failed to create splash sprite sheet image view\n");
        }
    }

    printf("Rain textures loaded (streak: %s, sheet: %s, blue noise: %s, splash: %s)\n",
           r.raindropStreakView ? "yes" : "no",
           r.rainSheetTileView ? "yes" : "no",
           r.blueNoiseView ? "yes" : "no",
           r.splashSpriteSheetView ? "yes" : "no");

    return true;
}

bool Renderer::createRainGraphicsPipelines() {
    printf("createRainGraphicsPipelines called: rainEnabled_=%d, initialized=%d, hdrRenderPass_=%p\n", 
           rainEnabled_, rain_.initialized, (void*)hdrRenderPass_);
    if (!rainEnabled_ || !rain_.initialized || !hdrRenderPass_) {
        printf("Skipping rain graphics pipelines (rain disabled or not initialized or no HDR render pass)\n");
        return true;  // Not an error if rain is disabled
    }

    printf("Creating rain graphics pipelines...\n");
    auto& r = rain_;
    std::string base = std::string(PC_ENGINE_SHADER_DIR);
    printf("Shader directory: %s\n", base.c_str());

    auto readShader = [&](const std::string& filename) -> std::vector<char> {
        return readShaderFile(base + "/" + filename);
    };

    // === Rain Particle Rendering Pipeline ===
    {
        auto vertCode = readShader("rain.vert.spv");
        auto fragCode = readShader("rain.frag.spv");
        if (vertCode.empty() || fragCode.empty()) {
            printf("Error: Failed to load rain shaders (vert size: %zu, frag size: %zu)\n", vertCode.size(), fragCode.size());
            printf("Looking for shaders in: %s\n", (base + "/rain.vert.spv").c_str());
            return false;
        }
        printf("Rain shaders loaded successfully (vert: %zu bytes, frag: %zu bytes)\n", vertCode.size(), fragCode.size());

        auto createModule = [&](const std::vector<char>& code) -> VkShaderModule {
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = code.size();
            info.pCode = reinterpret_cast<const uint32_t*>(code.data());
            VkShaderModule module = VK_NULL_HANDLE;
            VkResult result = vkCreateShaderModule(device_, &info, nullptr, &module);
            if (result != VK_SUCCESS) {
                printf("Error: Failed to create shader module (result: %d)\n", result);
                return VK_NULL_HANDLE;
            }
            return module;
        };

        VkShaderModule vert = createModule(vertCode);
        VkShaderModule frag = createModule(fragCode);
        if (vert == VK_NULL_HANDLE || frag == VK_NULL_HANDLE) {
            printf("Error: Failed to create rain shader modules\n");
            return false;
        }
        printf("Rain shader modules created successfully\n");

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert;
        stages[0].pName = "main";
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag;
        stages[1].pName = "main";

        // Vertex input: just UV coordinates (particles come from SSBO)
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(float) * 2;
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription attr{};
        attr.location = 0;
        attr.binding = 0;
        attr.format = VK_FORMAT_R32G32_SFLOAT;
        attr.offset = 0;

        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 1;
        vertexInput.pVertexAttributeDescriptions = &attr;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        VkDynamicState dynStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynStates;

        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;  // Billboards visible from all sides
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        // Disable depth test for particles to ensure visibility (can re-enable with soft particles later)
        depthStencil.depthTestEnable = VK_FALSE;
        depthStencil.depthWriteEnable = VK_FALSE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

        // Alpha blending for rain
        VkPipelineColorBlendAttachmentState colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlend.blendEnable = VK_TRUE;
        colorBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlend.colorBlendOp = VK_BLEND_OP_ADD;
        colorBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlend.alphaBlendOp = VK_BLEND_OP_ADD;
        colorBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | 
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlend;

        // Create descriptor set layout for render pipeline
        VkDescriptorSetLayoutBinding bindings[2]{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 2;
        layoutInfo.pBindings = bindings;
        VkResult layoutResult = vkCreateDescriptorSetLayout(device_, &layoutInfo, nullptr, &r.renderDescriptorLayout);
        if (layoutResult != VK_SUCCESS) {
            printf("Error: Failed to create rain render descriptor set layout (result: %d)\n", layoutResult);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }
        printf("Rain render descriptor set layout created\n");

        // Set 1: images (froxel density, depth, raindrop streak texture, fog params)
        VkDescriptorSetLayoutBinding imageBindings[4]{};
        imageBindings[0].binding = 0;
        imageBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBindings[0].descriptorCount = 1;
        imageBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        imageBindings[1].binding = 1;
        imageBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBindings[1].descriptorCount = 1;
        imageBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        imageBindings[2].binding = 2;
        imageBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBindings[2].descriptorCount = 1;
        imageBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        imageBindings[3].binding = 3;
        imageBindings[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        imageBindings[3].descriptorCount = 1;
        imageBindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo imageLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        imageLayoutInfo.bindingCount = 4;
        imageLayoutInfo.pBindings = imageBindings;
        VkDescriptorSetLayout renderImageLayout = VK_NULL_HANDLE;
        VkResult imageLayoutResult = vkCreateDescriptorSetLayout(device_, &imageLayoutInfo, nullptr, &renderImageLayout);
        if (imageLayoutResult != VK_SUCCESS) {
            printf("Error: Failed to create rain image descriptor set layout (result: %d)\n", imageLayoutResult);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }
        printf("Rain image descriptor set layout created\n");

        VkDescriptorSetLayout layouts[2] = {r.renderDescriptorLayout, renderImageLayout};
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayoutInfo.setLayoutCount = 2;
        pipelineLayoutInfo.pSetLayouts = layouts;
        VkResult pipelineLayoutResult = vkCreatePipelineLayout(device_, &pipelineLayoutInfo, nullptr, &r.renderPipelineLayout);
        if (pipelineLayoutResult != VK_SUCCESS) {
            printf("Error: Failed to create rain pipeline layout (result: %d)\n", pipelineLayoutResult);
            vkDestroyDescriptorSetLayout(device_, renderImageLayout, nullptr);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }
        printf("Rain pipeline layout created\n");

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewport;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamic;
        pipelineInfo.layout = r.renderPipelineLayout;
        pipelineInfo.renderPass = hdrRenderPass_;
        pipelineInfo.subpass = 0;

        VkResult pipelineResult = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.renderPipeline);
        if (pipelineResult != VK_SUCCESS) {
            printf("Error: Failed to create rain graphics pipeline (result: %d)\n", pipelineResult);
            vkDestroyPipelineLayout(device_, r.renderPipelineLayout, nullptr);
            vkDestroyDescriptorSetLayout(device_, renderImageLayout, nullptr);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }
        printf("Rain graphics pipeline created successfully\n");

        vkDestroyShaderModule(device_, vert, nullptr);
        vkDestroyShaderModule(device_, frag, nullptr);

        // Create descriptor pool and set for rendering
        VkDescriptorPoolSize poolSizes[3]{};
        poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        poolSizes[0].descriptorCount = 4;  // render params + fog params + sheet params + sheet fog params
        poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSizes[1].descriptorCount = 1;
        poolSizes[2].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        poolSizes[2].descriptorCount = 5;  // froxel density + depth + raindrop streak + sheet density + sheet texture

        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 4;  // render set + image set + sheet set + sheet image set
        poolInfo.poolSizeCount = 3;
        poolInfo.pPoolSizes = poolSizes;
        VkResult poolResult = vkCreateDescriptorPool(device_, &poolInfo, nullptr, &r.renderDescriptorPool);
        if (poolResult != VK_SUCCESS) {
            printf("Error: Failed to create rain descriptor pool (result: %d)\n", poolResult);
            return false;
        }
        printf("Rain descriptor pool created\n");

        // Allocate descriptor sets (will be updated in render methods)
        VkDescriptorSetLayout renderSetLayouts[2] = {r.renderDescriptorLayout, renderImageLayout};
        VkDescriptorSet renderSets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = r.renderDescriptorPool;
        allocInfo.descriptorSetCount = 2;
        allocInfo.pSetLayouts = renderSetLayouts;
        VkResult allocResult = vkAllocateDescriptorSets(device_, &allocInfo, renderSets);
        if (allocResult != VK_SUCCESS) {
            printf("Error: Failed to allocate rain descriptor sets (result: %d)\n", allocResult);
            return false;
        }
        printf("Rain descriptor sets allocated\n");
        r.renderDescriptorSet = renderSets[0];
        r.renderImageDescriptorSet = renderSets[1];  // Store second set
    }

    // === Rain Sheet Rendering Pipeline ===
    {
        printf("Creating rain sheet pipeline...\n");
        auto vertCode = readShader("rain_sheet.vert.spv");
        auto fragCode = readShader("rain_sheet.frag.spv");
        if (vertCode.empty() || fragCode.empty()) {
            printf("Warning: Rain sheet shaders not found, skipping sheet pipeline (vert: %zu, frag: %zu)\n", vertCode.size(), fragCode.size());
        } else {
            printf("Rain sheet shaders loaded (vert: %zu bytes, frag: %zu bytes)\n", vertCode.size(), fragCode.size());
            auto createModule = [&](const std::vector<char>& code) -> VkShaderModule {
                VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                info.codeSize = code.size();
                info.pCode = reinterpret_cast<const uint32_t*>(code.data());
                VkShaderModule module = VK_NULL_HANDLE;
                VkResult result = vkCreateShaderModule(device_, &info, nullptr, &module);
                if (result != VK_SUCCESS) {
                    printf("Error: Failed to create sheet shader module (result: %d)\n", result);
                    return VK_NULL_HANDLE;
                }
                return module;
            };

            VkShaderModule vert = createModule(vertCode);
            VkShaderModule frag = createModule(fragCode);
            if (vert == VK_NULL_HANDLE || frag == VK_NULL_HANDLE) {
                printf("Error: Failed to create sheet shader modules\n");
                return false;
            }
            printf("Sheet shader modules created\n");

            VkPipelineShaderStageCreateInfo stages[2]{};
            stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            stages[0].module = vert;
            stages[0].pName = "main";
            stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[1].module = frag;
            stages[1].pName = "main";

            // Vertex input: position (vec2) and sheet index (float) - interleaved
            VkVertexInputBindingDescription binding{};
            binding.binding = 0;
            binding.stride = sizeof(float) * 3;  // x, y, index
            binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

            VkVertexInputAttributeDescription attrs[2]{};
            attrs[0].location = 0;
            attrs[0].binding = 0;
            attrs[0].format = VK_FORMAT_R32G32_SFLOAT;
            attrs[0].offset = 0;
            attrs[1].location = 1;
            attrs[1].binding = 0;
            attrs[1].format = VK_FORMAT_R32_SFLOAT;
            attrs[1].offset = sizeof(float) * 2;

            VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            vertexInput.vertexBindingDescriptionCount = 1;
            vertexInput.pVertexBindingDescriptions = &binding;
            vertexInput.vertexAttributeDescriptionCount = 2;
            vertexInput.pVertexAttributeDescriptions = attrs;

            VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount = 1;
            viewport.scissorCount = 1;

            VkDynamicState dynStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount = 2;
            dynamic.pDynamicStates = dynStates;

            VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
            rasterizer.cullMode = VK_CULL_MODE_NONE;  // Double-sided
            rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rasterizer.lineWidth = 1.0f;

            VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

            VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
            depthStencil.depthTestEnable = VK_TRUE;
            depthStencil.depthWriteEnable = VK_FALSE;
            depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

            // Alpha blending for rain sheets
            VkPipelineColorBlendAttachmentState colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            colorBlend.blendEnable = VK_TRUE;
            colorBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            colorBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            colorBlend.colorBlendOp = VK_BLEND_OP_ADD;
            colorBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            colorBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            colorBlend.alphaBlendOp = VK_BLEND_OP_ADD;
            colorBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | 
                                        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

            VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            colorBlending.attachmentCount = 1;
            colorBlending.pAttachments = &colorBlend;

            // Descriptor set layout for sheet pipeline (similar to render pipeline)
            VkDescriptorSetLayoutBinding sheetBindings[1]{};
            sheetBindings[0].binding = 0;
            sheetBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            sheetBindings[0].descriptorCount = 1;
            sheetBindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

            VkDescriptorSetLayoutCreateInfo sheetLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            sheetLayoutInfo.bindingCount = 1;
            sheetLayoutInfo.pBindings = sheetBindings;
            VkResult sheetLayoutResult = vkCreateDescriptorSetLayout(device_, &sheetLayoutInfo, nullptr, &r.sheetDescriptorLayout);
            if (sheetLayoutResult != VK_SUCCESS) {
                printf("Error: Failed to create sheet descriptor set layout (result: %d)\n", sheetLayoutResult);
                vkDestroyShaderModule(device_, vert, nullptr);
                vkDestroyShaderModule(device_, frag, nullptr);
                return false;
            }

            // Sheet image layout (create one, or reuse from rain render pipeline)
            // Create a temporary image layout for sheets (we'll use renderImageDescriptorSet)
            VkDescriptorSetLayoutBinding imageBindings[3]{};
            imageBindings[0].binding = 0;
            imageBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            imageBindings[0].descriptorCount = 1;
            imageBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            imageBindings[1].binding = 1;
            imageBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            imageBindings[1].descriptorCount = 1;
            imageBindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            imageBindings[2].binding = 2;
            imageBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            imageBindings[2].descriptorCount = 1;
            imageBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

            VkDescriptorSetLayoutCreateInfo sheetImageLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            sheetImageLayoutInfo.bindingCount = 3;
            sheetImageLayoutInfo.pBindings = imageBindings;
            VkDescriptorSetLayout sheetImageLayout = VK_NULL_HANDLE;
            VkResult sheetImageLayoutResult = vkCreateDescriptorSetLayout(device_, &sheetImageLayoutInfo, nullptr, &sheetImageLayout);
            if (sheetImageLayoutResult != VK_SUCCESS) {
                printf("Error: Failed to create sheet image descriptor set layout (result: %d)\n", sheetImageLayoutResult);
                vkDestroyDescriptorSetLayout(device_, r.sheetDescriptorLayout, nullptr);
                vkDestroyShaderModule(device_, vert, nullptr);
                vkDestroyShaderModule(device_, frag, nullptr);
                return false;
            }

            VkDescriptorSetLayout sheetLayouts[2] = {r.sheetDescriptorLayout, sheetImageLayout};
            VkPipelineLayoutCreateInfo sheetPipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            sheetPipelineLayoutInfo.setLayoutCount = 2;
            sheetPipelineLayoutInfo.pSetLayouts = sheetLayouts;
            VkResult sheetPipelineLayoutResult = vkCreatePipelineLayout(device_, &sheetPipelineLayoutInfo, nullptr, &r.sheetPipelineLayout);
            if (sheetPipelineLayoutResult != VK_SUCCESS) {
                printf("Error: Failed to create sheet pipeline layout (result: %d)\n", sheetPipelineLayoutResult);
                vkDestroyDescriptorSetLayout(device_, sheetImageLayout, nullptr);
                vkDestroyDescriptorSetLayout(device_, r.sheetDescriptorLayout, nullptr);
                vkDestroyShaderModule(device_, vert, nullptr);
                vkDestroyShaderModule(device_, frag, nullptr);
                return false;
            }

            VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pipelineInfo.stageCount = 2;
            pipelineInfo.pStages = stages;
            pipelineInfo.pVertexInputState = &vertexInput;
            pipelineInfo.pInputAssemblyState = &inputAssembly;
            pipelineInfo.pViewportState = &viewport;
            pipelineInfo.pRasterizationState = &rasterizer;
            pipelineInfo.pMultisampleState = &multisample;
            pipelineInfo.pDepthStencilState = &depthStencil;
            pipelineInfo.pColorBlendState = &colorBlending;
            pipelineInfo.pDynamicState = &dynamic;
            pipelineInfo.layout = r.sheetPipelineLayout;
            pipelineInfo.renderPass = hdrRenderPass_;
            pipelineInfo.subpass = 0;

            VkResult sheetPipelineResult = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.sheetPipeline);
            if (sheetPipelineResult != VK_SUCCESS) {
                printf("Error: Failed to create sheet graphics pipeline (result: %d)\n", sheetPipelineResult);
                vkDestroyPipelineLayout(device_, r.sheetPipelineLayout, nullptr);
                vkDestroyDescriptorSetLayout(device_, sheetImageLayout, nullptr);
                vkDestroyDescriptorSetLayout(device_, r.sheetDescriptorLayout, nullptr);
                vkDestroyShaderModule(device_, vert, nullptr);
                vkDestroyShaderModule(device_, frag, nullptr);
                return false;
            }
            printf("Sheet pipeline created successfully\n");

            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            // Store sheetImageLayout for later use
            r.sheetImageLayout = sheetImageLayout;

            // Allocate sheet descriptor sets (params + images)
            VkDescriptorSetLayout sheetSetLayouts[2] = {r.sheetDescriptorLayout, r.sheetImageLayout};
            VkDescriptorSet sheetSets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
            VkDescriptorSetAllocateInfo sheetAllocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            sheetAllocInfo.descriptorPool = r.renderDescriptorPool;  // Reuse pool
            sheetAllocInfo.descriptorSetCount = 2;
            sheetAllocInfo.pSetLayouts = sheetSetLayouts;
            VkResult sheetAllocResult = vkAllocateDescriptorSets(device_, &sheetAllocInfo, sheetSets);
            if (sheetAllocResult != VK_SUCCESS) {
                printf("Error: Failed to allocate sheet descriptor sets (result: %d)\n", sheetAllocResult);
                vkDestroyDescriptorSetLayout(device_, r.sheetImageLayout, nullptr);
                return false;
            }
            r.sheetDescriptorSet = sheetSets[0];
            r.sheetImageDescriptorSet = sheetSets[1];  // Store separate image descriptor set for sheets
            printf("Sheet descriptor sets allocated (params=%p, images=%p)\n", 
                   (void*)r.sheetDescriptorSet, (void*)r.sheetImageDescriptorSet);
        }
    }

    printf("All rain graphics pipelines created successfully\n");
    return true;
}

void Renderer::destroyRainResources() {
    auto& r = rain_;

    if (!device_) {
        return;
    }

    if (r.sheetVertexBuffer) { vkDestroyBuffer(device_, r.sheetVertexBuffer, nullptr); r.sheetVertexBuffer = VK_NULL_HANDLE; }
    if (r.sheetVertexMemory) { vkFreeMemory(device_, r.sheetVertexMemory, nullptr); r.sheetVertexMemory = VK_NULL_HANDLE; }
    if (r.quadVertexBuffer) { vkDestroyBuffer(device_, r.quadVertexBuffer, nullptr); r.quadVertexBuffer = VK_NULL_HANDLE; }
    if (r.quadVertexMemory) { vkFreeMemory(device_, r.quadVertexMemory, nullptr); r.quadVertexMemory = VK_NULL_HANDLE; }

    if (r.raindropStreakView) { vkDestroyImageView(device_, r.raindropStreakView, nullptr); r.raindropStreakView = VK_NULL_HANDLE; }
    if (r.raindropStreakImage) { vkDestroyImage(device_, r.raindropStreakImage, nullptr); r.raindropStreakImage = VK_NULL_HANDLE; }
    if (r.raindropStreakMemory) { vkFreeMemory(device_, r.raindropStreakMemory, nullptr); r.raindropStreakMemory = VK_NULL_HANDLE; }

    if (r.rainSheetTileView) { vkDestroyImageView(device_, r.rainSheetTileView, nullptr); r.rainSheetTileView = VK_NULL_HANDLE; }
    if (r.rainSheetTileImage) { vkDestroyImage(device_, r.rainSheetTileImage, nullptr); r.rainSheetTileImage = VK_NULL_HANDLE; }
    if (r.rainSheetTileMemory) { vkFreeMemory(device_, r.rainSheetTileMemory, nullptr); r.rainSheetTileMemory = VK_NULL_HANDLE; }

    if (r.blueNoiseView) { vkDestroyImageView(device_, r.blueNoiseView, nullptr); r.blueNoiseView = VK_NULL_HANDLE; }
    if (r.blueNoiseImage) { vkDestroyImage(device_, r.blueNoiseImage, nullptr); r.blueNoiseImage = VK_NULL_HANDLE; }
    if (r.blueNoiseMemory) { vkFreeMemory(device_, r.blueNoiseMemory, nullptr); r.blueNoiseMemory = VK_NULL_HANDLE; }

    if (r.splashSpriteSheetView) { vkDestroyImageView(device_, r.splashSpriteSheetView, nullptr); r.splashSpriteSheetView = VK_NULL_HANDLE; }
    if (r.splashSpriteSheetImage) { vkDestroyImage(device_, r.splashSpriteSheetImage, nullptr); r.splashSpriteSheetImage = VK_NULL_HANDLE; }
    if (r.splashSpriteSheetMemory) { vkFreeMemory(device_, r.splashSpriteSheetMemory, nullptr); r.splashSpriteSheetMemory = VK_NULL_HANDLE; }

    if (r.splashPipeline) { vkDestroyPipeline(device_, r.splashPipeline, nullptr); r.splashPipeline = VK_NULL_HANDLE; }
    if (r.splashPipelineLayout) { vkDestroyPipelineLayout(device_, r.splashPipelineLayout, nullptr); r.splashPipelineLayout = VK_NULL_HANDLE; }
    if (r.splashImageLayout) { vkDestroyDescriptorSetLayout(device_, r.splashImageLayout, nullptr); r.splashImageLayout = VK_NULL_HANDLE; }
    if (r.splashDescriptorLayout) { vkDestroyDescriptorSetLayout(device_, r.splashDescriptorLayout, nullptr); r.splashDescriptorLayout = VK_NULL_HANDLE; }
    if (r.splashDescriptorPool) { vkDestroyDescriptorPool(device_, r.splashDescriptorPool, nullptr); r.splashDescriptorPool = VK_NULL_HANDLE; }
    destroyBuffer(r.splashBuffer);

    if (r.simulatePipeline) { vkDestroyPipeline(device_, r.simulatePipeline, nullptr); r.simulatePipeline = VK_NULL_HANDLE; }
    if (r.renderPipeline) { vkDestroyPipeline(device_, r.renderPipeline, nullptr); r.renderPipeline = VK_NULL_HANDLE; }
    if (r.sheetPipeline) { vkDestroyPipeline(device_, r.sheetPipeline, nullptr); r.sheetPipeline = VK_NULL_HANDLE; }

    if (r.computePipelineLayout) { vkDestroyPipelineLayout(device_, r.computePipelineLayout, nullptr); r.computePipelineLayout = VK_NULL_HANDLE; }
    if (r.renderPipelineLayout) { vkDestroyPipelineLayout(device_, r.renderPipelineLayout, nullptr); r.renderPipelineLayout = VK_NULL_HANDLE; }
    if (r.sheetPipelineLayout) { vkDestroyPipelineLayout(device_, r.sheetPipelineLayout, nullptr); r.sheetPipelineLayout = VK_NULL_HANDLE; }

    if (r.computeDescriptorPool) { vkDestroyDescriptorPool(device_, r.computeDescriptorPool, nullptr); r.computeDescriptorPool = VK_NULL_HANDLE; }
    if (r.renderDescriptorPool) { vkDestroyDescriptorPool(device_, r.renderDescriptorPool, nullptr); r.renderDescriptorPool = VK_NULL_HANDLE; }

    if (r.computeDescriptorLayout) { vkDestroyDescriptorSetLayout(device_, r.computeDescriptorLayout, nullptr); r.computeDescriptorLayout = VK_NULL_HANDLE; }
    if (r.renderDescriptorLayout) { vkDestroyDescriptorSetLayout(device_, r.renderDescriptorLayout, nullptr); r.renderDescriptorLayout = VK_NULL_HANDLE; }
    if (r.sheetDescriptorLayout) { vkDestroyDescriptorSetLayout(device_, r.sheetDescriptorLayout, nullptr); r.sheetDescriptorLayout = VK_NULL_HANDLE; }
    if (r.sheetImageLayout) { vkDestroyDescriptorSetLayout(device_, r.sheetImageLayout, nullptr); r.sheetImageLayout = VK_NULL_HANDLE; }

    destroyBuffer(r.particleBufferA);
    destroyBuffer(r.particleBufferB);
    destroyBuffer(r.paramsBuffer);
    destroyBuffer(r.renderParamsBuffer);
    destroyBuffer(r.sheetParamsBuffer);
    destroyBuffer(r.fogParamsBuffer);

    r.initialized = false;
}

void Renderer::initializeRainParticles() {
    printf("initializeRainParticles: starting (count=%u)\n", rain_.particleCount);
    fflush(stdout);
    auto& r = rain_;
    if (r.particleCount == 0) {
        printf("initializeRainParticles: skipped (count=0)\n");
        fflush(stdout);
        return;
    }
    printf("initializeRainParticles: creating particles vector\n");
    fflush(stdout);

    std::mt19937 rng(42);  // Fixed seed for deterministic
    std::uniform_real_distribution<float> posX(-rainVolumeWidth_ * 0.5f, rainVolumeWidth_ * 0.5f);
    std::uniform_real_distribution<float> posY(-rainVolumeHeight_ * 0.5f, rainVolumeHeight_ * 0.5f);
    std::uniform_real_distribution<float> posZ(-rainVolumeDepth_ * 0.5f, rainVolumeDepth_ * 0.5f);
    std::uniform_real_distribution<float> seedDist(0.0f, 10000.0f);

    std::vector<RainParticle> particles(r.particleCount);
    for (uint32_t i = 0; i < r.particleCount; ++i) {
        particles[i].position = glm::vec3(posX(rng), posY(rng), posZ(rng));
        particles[i].seed = seedDist(rng);
        // Terminal velocity = fall speed / drag (drag is 1.2)
        particles[i].velocity = glm::vec3(0.0f, -rainFallSpeed_ / 1.2f, 0.0f);
        particles[i].lifetime = 0.0f;
    }

    // Upload to buffers - if mapped (host-visible), copy directly
    // If device-local, we'd need staging buffer (simplified for now - use staging if needed)
    printf("initializeRainParticles: copying to buffers (A mapped=%p, B mapped=%p)\n", 
           (void*)r.particleBufferA.mapped, (void*)r.particleBufferB.mapped);
    fflush(stdout);
    if (r.particleBufferA.mapped) {
        std::memcpy(r.particleBufferA.mapped, particles.data(), sizeof(RainParticle) * r.particleCount);
        printf("initializeRainParticles: copied to buffer A\n");
        fflush(stdout);
    }
    if (r.particleBufferB.mapped) {
        std::memcpy(r.particleBufferB.mapped, particles.data(), sizeof(RainParticle) * r.particleCount);
        printf("initializeRainParticles: copied to buffer B\n");
        fflush(stdout);
    }
    printf("initializeRainParticles: complete\n");
    fflush(stdout);
}

void Renderer::updateRainSimulation(float deltaSeconds) {
    if (!rainEnabled_ || !rain_.initialized) {
        return;
    }

    auto& r = rain_;

    // Update simulation parameters
    if (r.paramsBuffer.mapped) {
        struct RainParams {
            glm::vec4 volumeSize;      // xyz = half extents, w = dt
            glm::vec4 cameraPos;       // xyz = camera position, w = time
            glm::vec4 prevCameraPos;   // xyz = previous camera position, w = unused
            glm::vec4 gravityWind;     // xyz = gravity, w = wind strength
            glm::vec4 dragNoise;       // x = drag, y = noise scale, z = noise time, w = blue noise offset
        };
        
        RainParams params{};
        params.volumeSize = glm::vec4(rainVolumeWidth_ * 0.5f, rainVolumeHeight_ * 0.5f, rainVolumeDepth_ * 0.5f, deltaSeconds);
        params.cameraPos = glm::vec4(cameraPos_, time_);
        params.prevCameraPos = glm::vec4(hasPrevViewProj_ ? prevCameraPos_ : cameraPos_, 0.0f);
        params.gravityWind = glm::vec4(0.0f, -rainFallSpeed_, 0.0f, rainWindStrength_);
        params.dragNoise = glm::vec4(1.2f, 0.1f, time_, static_cast<float>(frameCounter_));

        std::memcpy(r.paramsBuffer.mapped, &params, sizeof(params));
    }

    // Update descriptor set bindings for ping-pong
    VkDescriptorBufferInfo inputInfo{};
    inputInfo.buffer = (r.pingPong ? r.particleBufferB : r.particleBufferA).buffer;
    inputInfo.offset = 0;
    inputInfo.range = VK_WHOLE_SIZE;

    VkDescriptorBufferInfo outputInfo{};
    outputInfo.buffer = (r.pingPong ? r.particleBufferA : r.particleBufferB).buffer;
    outputInfo.offset = 0;
    outputInfo.range = VK_WHOLE_SIZE;

    VkDescriptorImageInfo blueNoiseInfo{};
    if (r.blueNoiseView && textureSampler_) {
        blueNoiseInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        blueNoiseInfo.imageView = r.blueNoiseView;
        blueNoiseInfo.sampler = textureSampler_;
    }

    VkWriteDescriptorSet writes[3]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = r.computeDescriptorSet;
    writes[0].dstBinding = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].descriptorCount = 1;
    writes[0].pBufferInfo = &inputInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = r.computeDescriptorSet;
    writes[1].dstBinding = 2;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].descriptorCount = 1;
    writes[1].pBufferInfo = &outputInfo;

    if (r.blueNoiseView) {
        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = r.computeDescriptorSet;
        writes[2].dstBinding = 3;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[2].descriptorCount = 1;
        writes[2].pImageInfo = &blueNoiseInfo;
        vkUpdateDescriptorSets(device_, 3, writes, 0, nullptr);
    } else {
        vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
    }
}

void Renderer::renderRain(VkCommandBuffer cmd, const glm::mat4& view, const glm::mat4& proj) {
    static int callCount = 0;
    callCount++;
    if (callCount == 1) {
        printf("renderRain: called (enabled=%d, initialized=%d, renderPipeline=%p)\n",
               rainEnabled_, rain_.initialized, (void*)rain_.renderPipeline);
        fflush(stdout);
    }
    if (!rainEnabled_ || !rain_.initialized || !rain_.renderPipeline) {
        if (callCount == 1) {
            printf("renderRain: early return (checks failed)\n");
            fflush(stdout);
        }
        return;
    }
    if (!volumetricsReady_ || volumetrics_.densityView == VK_NULL_HANDLE || hdrDepthView_ == VK_NULL_HANDLE) {
        if (callCount == 1) {
            printf("renderRain: early return (volumetrics not ready)\n");
            fflush(stdout);
        }
        return;  // Volumetrics not ready yet
    }

    if (callCount == 1) {
        printf("renderRain: starting render\n");
        fflush(stdout);
    }
    auto& r = rain_;
    auto& v = volumetrics_;

    // Update render parameters
    if (r.renderParamsBuffer.mapped) {
        struct RainRenderParams {
            glm::mat4 viewProj;
            glm::mat4 view;
            glm::vec4 cameraPos;
            glm::vec4 volumeSize;      // xyz = half extents, w = screen width
            glm::vec4 rainParams;      // x = drop width, y = min streak, z = max streak, w = intensity
            glm::vec4 screenParams;    // xy = screen size
        };

        RainRenderParams params{};
        params.viewProj = proj * view;
        params.view = view;
        params.cameraPos = glm::vec4(cameraPos_, 1.0f);
        // w stores shutter time for streak length; use ~1/60s by default
        params.volumeSize = glm::vec4(rainVolumeWidth_ * 0.5f, rainVolumeHeight_ * 0.5f, 
                                     rainVolumeDepth_ * 0.5f, 1.0f / 60.0f);
        params.rainParams = glm::vec4(rainDropWidth_, rainMinStreak_, rainMaxStreak_, rainIntensity_);
        params.screenParams = glm::vec4(static_cast<float>(hdrExtent_.width), 
                                       static_cast<float>(hdrExtent_.height), 0.0f, 0.0f);

        std::memcpy(r.renderParamsBuffer.mapped, &params, sizeof(params));
    }

    // Update fog parameters
    struct RainFogParams {
        glm::vec4 fogColor;        // xyz = fog color, w = fog intensity scale
        glm::vec4 fogParams;       // x = near, y = far, z = soft particle scale, w = depth fade distance
    };
    RainFogParams fogParams{};
    fogParams.fogColor = glm::vec4(fogColor_, 0.3f);
    fogParams.fogParams = glm::vec4(0.5f, 250.0f, 0.5f, 5.0f);
    // Store fog params in a small buffer if needed (or use push constants)

    // Update descriptor set with current particle buffer
    VkDescriptorBufferInfo renderParamsInfo{};
    renderParamsInfo.buffer = r.renderParamsBuffer.buffer;
    renderParamsInfo.offset = 0;
    renderParamsInfo.range = VK_WHOLE_SIZE;

    // After compute we flipped pingPong; the latest data is in the buffer we just wrote to
    VkDescriptorBufferInfo particleInfo{};
    particleInfo.buffer = (r.pingPong ? r.particleBufferB : r.particleBufferA).buffer;
    particleInfo.offset = 0;
    particleInfo.range = VK_WHOLE_SIZE;

    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = r.renderDescriptorSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[0].descriptorCount = 1;
    writes[0].pBufferInfo = &renderParamsInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = r.renderDescriptorSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].descriptorCount = 1;
    writes[1].pBufferInfo = &particleInfo;

    // Update image descriptor set (froxel density, depth, fog params)
    if (v.densityView && hdrDepthView_ && r.renderImageDescriptorSet != VK_NULL_HANDLE && textureSampler_ != VK_NULL_HANDLE) {
        VkDescriptorImageInfo densityInfo{};
        densityInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        densityInfo.imageView = v.densityView;
        densityInfo.sampler = textureSampler_;

        VkDescriptorImageInfo depthInfo{};
        depthInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        depthInfo.imageView = hdrDepthView_;
        depthInfo.sampler = textureSampler_;

        VkDescriptorImageInfo streakInfo{};
        if (r.raindropStreakView) {
            streakInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            streakInfo.imageView = r.raindropStreakView;
            streakInfo.sampler = textureSampler_;
        }

        // Update fog params buffer
        if (r.fogParamsBuffer.mapped) {
            std::memcpy(r.fogParamsBuffer.mapped, &fogParams, sizeof(fogParams));
        }

        VkDescriptorBufferInfo fogParamsInfo{};
        fogParamsInfo.buffer = r.fogParamsBuffer.buffer;
        fogParamsInfo.offset = 0;
        fogParamsInfo.range = sizeof(fogParams);

        VkWriteDescriptorSet imageWrites[4]{};
        imageWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        imageWrites[0].dstSet = r.renderImageDescriptorSet;
        imageWrites[0].dstBinding = 0;
        imageWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageWrites[0].descriptorCount = 1;
        imageWrites[0].pImageInfo = &densityInfo;

        imageWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        imageWrites[1].dstSet = r.renderImageDescriptorSet;
        imageWrites[1].dstBinding = 1;
        imageWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageWrites[1].descriptorCount = 1;
        imageWrites[1].pImageInfo = &depthInfo;

        imageWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        imageWrites[2].dstSet = r.renderImageDescriptorSet;
        imageWrites[2].dstBinding = 2;
        imageWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageWrites[2].descriptorCount = 1;
        imageWrites[2].pImageInfo = r.raindropStreakView ? &streakInfo : &densityInfo;  // Fallback to density if streak not loaded

        imageWrites[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        imageWrites[3].dstSet = r.renderImageDescriptorSet;
        imageWrites[3].dstBinding = 3;
        imageWrites[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        imageWrites[3].descriptorCount = 1;
        imageWrites[3].pBufferInfo = &fogParamsInfo;

        vkUpdateDescriptorSets(device_, 4, imageWrites, 0, nullptr);
    }

    vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);

    if (callCount == 1) {
        printf("renderRain: about to bind pipeline and render\n");
        fflush(stdout);
    }
    // Render rain particles
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.renderPipeline);
    if (callCount == 1) {
        printf("renderRain: pipeline bound, binding descriptor sets\n");
        fflush(stdout);
    }
    
    // Bind descriptor sets (both set 0 and set 1)
    VkDescriptorSet sets[2] = {r.renderDescriptorSet, r.renderImageDescriptorSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.renderPipelineLayout, 0, 2, sets, 0, nullptr);
    if (callCount == 1) {
        printf("renderRain: descriptor sets bound\n");
        fflush(stdout);
    }

    // Bind quad vertex buffer
    VkDeviceSize offsets[1] = {0};
    vkCmdBindVertexBuffers(cmd, 0, 1, &r.quadVertexBuffer, offsets);
    if (callCount == 1) {
        printf("renderRain: vertex buffer bound, drawing %u instances\n", r.particleCount);
        fflush(stdout);
    }

    // Draw instanced (6 vertices per quad, r.particleCount instances)
    vkCmdDraw(cmd, 6, r.particleCount, 0, 0);
    if (callCount == 1) {
        printf("renderRain: draw complete\n");
        fflush(stdout);
    }
}

void Renderer::renderRainSheets(VkCommandBuffer cmd, const glm::mat4& view, const glm::mat4& proj) {
    static int callCount = 0;
    callCount++;
    if (callCount == 1) {
        printf("renderRainSheets: called (enabled=%d, initialized=%d, sheetPipeline=%p)\n",
               rainEnabled_, rain_.initialized, (void*)rain_.sheetPipeline);
        fflush(stdout);
    }
    if (!rainEnabled_ || !rain_.initialized || !rain_.sheetPipeline) {
        if (callCount == 1) {
            printf("renderRainSheets: early return (checks failed)\n");
            fflush(stdout);
        }
        return;
    }
    if (!volumetricsReady_ || volumetrics_.densityView == VK_NULL_HANDLE) {
        if (callCount == 1) {
            printf("renderRainSheets: early return (volumetrics not ready)\n");
            fflush(stdout);
        }
        return;  // Volumetrics not ready yet
    }

    if (callCount == 1) {
        printf("renderRainSheets: starting render\n");
        fflush(stdout);
    }
    auto& r = rain_;

    // Update sheet parameters
    if (r.sheetParamsBuffer.mapped) {
        struct RainSheetParams {
            glm::mat4 viewProj;
            glm::vec4 cameraPos;
            glm::vec4 sheetParams;     // x = distance, y = width, z = scroll speed, w = time
            glm::vec4 fadeParams;      // x = near fade start, y = near fade end, z = far fade start, w = far fade end
            glm::vec4 renderParams;    // x = alpha, yzw = reserved
        };
        
        RainSheetParams params{};
        params.viewProj = proj * view;
        params.cameraPos = glm::vec4(cameraPos_, 1.0f);
        params.sheetParams = glm::vec4(rainSheetDistance_, rainSheetWidth_, rainScrollSpeed_, time_);
        params.fadeParams = glm::vec4(20.0f, 40.0f, 60.0f, 100.0f);  // Fade near 20-40m, far 60-100m
        params.renderParams = glm::vec4(rainSheetAlpha_, 0.0f, 0.0f, 0.0f);

        std::memcpy(r.sheetParamsBuffer.mapped, &params, sizeof(params));
    }

    if (callCount == 1) {
        printf("renderRainSheets: updating sheet descriptor set\n");
        fflush(stdout);
    }
    // Update sheet descriptor set
    VkDescriptorBufferInfo sheetParamsInfo{};
    sheetParamsInfo.buffer = r.sheetParamsBuffer.buffer;
    sheetParamsInfo.offset = 0;
    sheetParamsInfo.range = VK_WHOLE_SIZE;

    VkWriteDescriptorSet sheetWrite{};
    sheetWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    sheetWrite.dstSet = r.sheetDescriptorSet;
    sheetWrite.dstBinding = 0;
    sheetWrite.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    sheetWrite.descriptorCount = 1;
    sheetWrite.pBufferInfo = &sheetParamsInfo;

    if (callCount == 1) {
        printf("renderRainSheets: calling vkUpdateDescriptorSets for sheet params\n");
        fflush(stdout);
    }
    vkUpdateDescriptorSets(device_, 1, &sheetWrite, 0, nullptr);
    if (callCount == 1) {
        printf("renderRainSheets: sheet descriptor set updated\n");
        fflush(stdout);
    }

    // Update image descriptor set to include rain sheet texture
    // Sheets use binding 1 for the sheet texture (depth is not needed for sheets)
    if (callCount == 1) {
        printf("renderRainSheets: checking image descriptor set (tileView=%p, imageSet=%p, sampler=%p)\n",
               (void*)r.rainSheetTileView, (void*)r.sheetImageDescriptorSet, (void*)textureSampler_);
        fflush(stdout);
    }
    if (r.rainSheetTileView && r.sheetImageDescriptorSet != VK_NULL_HANDLE && textureSampler_ != VK_NULL_HANDLE) {
        auto& v = volumetrics_;
        if (callCount == 1) {
            printf("renderRainSheets: checking density view (%p)\n", (void*)v.densityView);
            fflush(stdout);
        }
        if (v.densityView == VK_NULL_HANDLE) {
            printf("Warning: Volumetric density view not ready for rain sheets\n");
            return;
        }
        if (callCount == 1) {
            printf("renderRainSheets: creating image descriptor infos\n");
            fflush(stdout);
        }
        VkDescriptorImageInfo densityInfo{};
        densityInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        densityInfo.imageView = v.densityView;
        densityInfo.sampler = textureSampler_;

        VkDescriptorImageInfo sheetTextureInfo{};
        sheetTextureInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        sheetTextureInfo.imageView = r.rainSheetTileView;
        sheetTextureInfo.sampler = textureSampler_;

        // Fog params buffer
        struct RainFogParams {
            glm::vec4 fogColor;
            glm::vec4 fogParams;
        };
        RainFogParams fogParams{};
        fogParams.fogColor = glm::vec4(fogColor_, 0.3f);
        fogParams.fogParams = glm::vec4(0.5f, 250.0f, 0.5f, 5.0f);
        if (r.fogParamsBuffer.mapped) {
            std::memcpy(r.fogParamsBuffer.mapped, &fogParams, sizeof(fogParams));
        }
        VkDescriptorBufferInfo fogParamsInfo{};
        fogParamsInfo.buffer = r.fogParamsBuffer.buffer;
        fogParamsInfo.offset = 0;
        fogParamsInfo.range = sizeof(fogParams);

        VkWriteDescriptorSet sheetImageWrites[3]{};
        sheetImageWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sheetImageWrites[0].dstSet = r.sheetImageDescriptorSet;
        sheetImageWrites[0].dstBinding = 0;
        sheetImageWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sheetImageWrites[0].descriptorCount = 1;
        sheetImageWrites[0].pImageInfo = &densityInfo;

        sheetImageWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sheetImageWrites[1].dstSet = r.sheetImageDescriptorSet;
        sheetImageWrites[1].dstBinding = 1;
        sheetImageWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sheetImageWrites[1].descriptorCount = 1;
        sheetImageWrites[1].pImageInfo = &sheetTextureInfo;

        sheetImageWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sheetImageWrites[2].dstSet = r.sheetImageDescriptorSet;
        sheetImageWrites[2].dstBinding = 2;
        sheetImageWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        sheetImageWrites[2].descriptorCount = 1;
        sheetImageWrites[2].pBufferInfo = &fogParamsInfo;

        if (callCount == 1) {
            printf("renderRainSheets: calling vkUpdateDescriptorSets for image descriptors\n");
            fflush(stdout);
        }
        vkUpdateDescriptorSets(device_, 3, sheetImageWrites, 0, nullptr);
        if (callCount == 1) {
            printf("renderRainSheets: image descriptor sets updated\n");
            fflush(stdout);
        }
    }

    if (callCount == 1) {
        printf("renderRainSheets: after image descriptor update block\n");
        fflush(stdout);
    }

    // Render rain sheets
    if (callCount == 1) {
        printf("renderRainSheets: validating resources before render\n");
        fflush(stdout);
    }
    if (r.sheetPipeline == VK_NULL_HANDLE || r.sheetDescriptorSet == VK_NULL_HANDLE || 
        r.sheetImageDescriptorSet == VK_NULL_HANDLE || r.sheetVertexBuffer == VK_NULL_HANDLE || 
        r.sheetVertexCount == 0) {
        printf("Warning: Cannot render rain sheets - missing resources (pipeline=%p, descSet=%p, imageSet=%p, vb=%p, count=%u)\n",
               (void*)r.sheetPipeline, (void*)r.sheetDescriptorSet, (void*)r.sheetImageDescriptorSet, 
               (void*)r.sheetVertexBuffer, r.sheetVertexCount);
        return;
    }

    if (callCount == 1) {
        printf("renderRainSheets: binding pipeline\n");
        fflush(stdout);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.sheetPipeline);

    if (callCount == 1) {
        printf("renderRainSheets: binding descriptor sets\n");
        fflush(stdout);
    }
    VkDescriptorSet sets[2] = {r.sheetDescriptorSet, r.sheetImageDescriptorSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.sheetPipelineLayout, 0, 2, sets, 0, nullptr);
    if (callCount == 1) {
        printf("renderRainSheets: descriptor sets bound\n");
        fflush(stdout);
    }

    // Bind vertex buffer (position and sheet index are interleaved)
    if (callCount == 1) {
        printf("renderRainSheets: binding vertex buffer (buffer=%p, count=%u)\n",
               (void*)r.sheetVertexBuffer, r.sheetVertexCount);
        fflush(stdout);
    }
    VkDeviceSize offsets[1] = {0};
    vkCmdBindVertexBuffers(cmd, 0, 1, &r.sheetVertexBuffer, offsets);
    if (callCount == 1) {
        printf("renderRainSheets: vertex buffer bound\n");
        fflush(stdout);
    }

    // Draw all sheets (12 sheets, 6 vertices each = 72 vertices total)
    if (callCount == 1) {
        printf("renderRainSheets: calling vkCmdDraw (vertexCount=%u)\n", r.sheetVertexCount);
        fflush(stdout);
    }
    vkCmdDraw(cmd, r.sheetVertexCount, 1, 0, 0);
    if (callCount == 1) {
        printf("renderRainSheets: draw complete\n");
        fflush(stdout);
    }
}

bool Renderer::createSplashResources() {
    printf("createSplashResources called: rainEnabled_=%d, initialized=%d, hdrRenderPass_=%p\n",
           rainEnabled_, rain_.initialized, (void*)hdrRenderPass_);
    if (!rainEnabled_ || !rain_.initialized) {
        printf("Skipping splash resources (rain disabled or not initialized)\n");
        return true;
    }
    if (!hdrRenderPass_) {
        printf("Error: hdrRenderPass_ not available for splash resources\n");
        return false;
    }

    auto& r = rain_;
    printf("Creating splash resources...\n");

    // Create splash sprite buffer (max 512 splashes)
    const uint32_t maxSplashes = 512;
    struct SplashSprite {
        glm::vec3 position;
        float frame;
        glm::vec2 scale;
        float lifetime;
        float maxLifetime;
    };

    size_t splashBufferSize = sizeof(SplashSprite) * maxSplashes;
    if (!createBuffer(r.splashBuffer,
                     static_cast<VkDeviceSize>(splashBufferSize),
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     true)) {
        return false;
    }

    // Create descriptor set layout for splashes
    {
        VkDescriptorSetLayoutBinding bindings[2]{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 2;
        layoutInfo.pBindings = bindings;
        if (vkCreateDescriptorSetLayout(device_, &layoutInfo, nullptr, &r.splashDescriptorLayout) != VK_SUCCESS) {
            return false;
        }
    }

    // Create descriptor pool and set
    {
        VkDescriptorPoolSize poolSizes[2]{};
        poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        poolSizes[0].descriptorCount = 1;
        poolSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSizes[1].descriptorCount = 1;

        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 2;
        poolInfo.pPoolSizes = poolSizes;
        if (vkCreateDescriptorPool(device_, &poolInfo, nullptr, &r.splashDescriptorPool) != VK_SUCCESS) {
            return false;
        }

        VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocInfo.descriptorPool = r.splashDescriptorPool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &r.splashDescriptorLayout;
        if (vkAllocateDescriptorSets(device_, &allocInfo, &r.splashDescriptorSet) != VK_SUCCESS) {
            return false;
        }
    }

    // Create graphics pipeline for splashes
    {
        auto readShader = [&](const std::string& name) -> std::vector<char> {
            std::string shaderDir = PC_ENGINE_SHADER_DIR;
            std::string path = shaderDir + "/" + name;
            std::ifstream file(path, std::ios::ate | std::ios::binary);
            if (!file.is_open()) return {};
            size_t size = file.tellg();
            file.seekg(0);
            std::vector<char> buffer(size);
            file.read(buffer.data(), size);
            return buffer;
        };

        auto vertCode = readShader("splash.vert.spv");
        auto fragCode = readShader("splash.frag.spv");
        if (vertCode.empty() || fragCode.empty()) {
            printf("Warning: Splash shaders not found, skipping splash pipeline\n");
            return true;  // Not critical
        }
        printf("Splash shaders loaded, creating pipeline...\n");

        auto createModule = [&](const std::vector<char>& code) -> VkShaderModule {
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = code.size();
            info.pCode = reinterpret_cast<const uint32_t*>(code.data());
            VkShaderModule module = VK_NULL_HANDLE;
            vkCreateShaderModule(device_, &info, nullptr, &module);
            return module;
        };

        VkShaderModule vert = createModule(vertCode);
        VkShaderModule frag = createModule(fragCode);

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert;
        stages[0].pName = "main";
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag;
        stages[1].pName = "main";

        // Vertex input: simple UV quad (reuse rain quad)
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(float) * 2;
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription attr{};
        attr.location = 0;
        attr.binding = 0;
        attr.format = VK_FORMAT_R32G32_SFLOAT;
        attr.offset = 0;

        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 1;
        vertexInput.pVertexAttributeDescriptions = &attr;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        VkDynamicState dynStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynStates;

        VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depthStencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_FALSE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

        // Alpha blending
        VkPipelineColorBlendAttachmentState colorBlend{};
        colorBlend.blendEnable = VK_TRUE;
        colorBlend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colorBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlend.colorBlendOp = VK_BLEND_OP_ADD;
        colorBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        colorBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        colorBlend.alphaBlendOp = VK_BLEND_OP_ADD;
        colorBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | 
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo colorBlending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        colorBlending.attachmentCount = 1;
        colorBlending.pAttachments = &colorBlend;

        // Descriptor set layout for images (sprite sheet) - create permanent layout
        VkDescriptorSetLayoutBinding imageBinding{};
        imageBinding.binding = 0;
        imageBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageBinding.descriptorCount = 1;
        imageBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo imageLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        imageLayoutInfo.bindingCount = 1;
        imageLayoutInfo.pBindings = &imageBinding;
        if (vkCreateDescriptorSetLayout(device_, &imageLayoutInfo, nullptr, &r.splashImageLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }

        VkDescriptorSetLayout layouts[2] = {r.splashDescriptorLayout, r.splashImageLayout};
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayoutInfo.setLayoutCount = 2;
        pipelineLayoutInfo.pSetLayouts = layouts;
        if (vkCreatePipelineLayout(device_, &pipelineLayoutInfo, nullptr, &r.splashPipelineLayout) != VK_SUCCESS) {
            vkDestroyDescriptorSetLayout(device_, r.splashImageLayout, nullptr);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }

        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewport;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlending;
        pipelineInfo.pDynamicState = &dynamic;
        pipelineInfo.layout = r.splashPipelineLayout;
        pipelineInfo.renderPass = hdrRenderPass_;
        pipelineInfo.subpass = 0;

        if (vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.splashPipeline) != VK_SUCCESS) {
            printf("Error: Failed to create splash graphics pipeline\n");
            vkDestroyPipelineLayout(device_, r.splashPipelineLayout, nullptr);
            vkDestroyDescriptorSetLayout(device_, r.splashImageLayout, nullptr);
            vkDestroyShaderModule(device_, vert, nullptr);
            vkDestroyShaderModule(device_, frag, nullptr);
            return false;
        }

        vkDestroyShaderModule(device_, vert, nullptr);
        vkDestroyShaderModule(device_, frag, nullptr);
        // Keep splashImageLayout - it's permanent now
        printf("Splash pipeline created successfully\n");
        
        // Allocate permanent image descriptor set
        {
            VkDescriptorPoolSize poolSize{};
            poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            poolSize.descriptorCount = 1;
            VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            poolInfo.maxSets = 1;
            poolInfo.poolSizeCount = 1;
            poolInfo.pPoolSizes = &poolSize;
            VkDescriptorPool imagePool = VK_NULL_HANDLE;
            if (vkCreateDescriptorPool(device_, &poolInfo, nullptr, &imagePool) == VK_SUCCESS) {
                VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                allocInfo.descriptorPool = imagePool;
                allocInfo.descriptorSetCount = 1;
                allocInfo.pSetLayouts = &r.splashImageLayout;
                if (vkAllocateDescriptorSets(device_, &allocInfo, &r.splashImageDescriptorSet) != VK_SUCCESS) {
                    vkDestroyDescriptorPool(device_, imagePool, nullptr);
                } else {
                    // Store the pool in renderDescriptorPool for cleanup (we'll need to track it separately if needed)
                    // For now, we'll reuse the existing pool or create a dedicated one
                    printf("Splash image descriptor set allocated\n");
                }
            }
        }
    }

    printf("Splash resources created successfully\n");
    return true;
}

void Renderer::updateSplashSystem(float deltaSeconds) {
    if (!rainEnabled_ || !rain_.initialized || !rain_.splashBuffer.mapped) {
        return;
    }

    auto& r = rain_;

    struct SplashSprite {
        glm::vec3 position;
        float frame;
        glm::vec2 scale;
        float lifetime;
        float maxLifetime;
    };

    const uint32_t maxSplashes = 512;
    SplashSprite* splashes = static_cast<SplashSprite*>(r.splashBuffer.mapped);

    // Update existing splashes and remove dead ones
    uint32_t activeCount = 0;
    for (uint32_t i = 0; i < maxSplashes; ++i) {
        if (splashes[i].lifetime > 0.0f) {
            splashes[i].lifetime -= deltaSeconds;
            if (splashes[i].lifetime > 0.0f) {
                // Update animation frame (assuming 4x4 sprite sheet = 16 frames)
                float normalizedLifetime = 1.0f - (splashes[i].lifetime / splashes[i].maxLifetime);
                splashes[i].frame = normalizedLifetime * 16.0f;
                if (i != activeCount) {
                    splashes[activeCount] = splashes[i];
                }
                activeCount++;
            }
        }
    }

    // Check rain particles for ground hits (probabilistic spawning)
    if (r.particleBufferA.mapped && activeCount < maxSplashes * 0.9f) {
        RainParticle* particles = static_cast<RainParticle*>(r.particleBufferA.mapped);
        std::mt19937 rng(static_cast<uint32_t>(time_ * 1000.0f));
        std::uniform_real_distribution<float> probDist(0.0f, 1.0f);
        std::uniform_real_distribution<float> scaleDist(0.3f, 0.6f);

        for (uint32_t i = 0; i < r.particleCount && activeCount < maxSplashes; ++i) {
            const auto& p = particles[i];
            
            // Check if particle is near ground (y < 0.5) and moving down fast
            if (p.position.y < 0.5f && p.velocity.y < -5.0f) {
                // Probabilistic spawn (low chance per frame)
                if (probDist(rng) < 0.001f * deltaSeconds * 60.0f) {
                    SplashSprite splash{};
                    splash.position = p.position;
                    splash.position.y = 0.0f;  // Ground level
                    splash.frame = 0.0f;
                    splash.scale = glm::vec2(scaleDist(rng));
                    splash.maxLifetime = 0.5f + probDist(rng) * 0.3f;
                    splash.lifetime = splash.maxLifetime;
                    
                    splashes[activeCount++] = splash;
                }
            }
        }
    }

    // Clear remaining slots
    for (uint32_t i = activeCount; i < maxSplashes; ++i) {
        splashes[i].lifetime = 0.0f;
    }
}

void Renderer::renderSplashes(VkCommandBuffer cmd, const glm::mat4& view, const glm::mat4& proj) {
    static int callCount = 0;
    callCount++;
    if (callCount == 1) {
        printf("renderSplashes: called (enabled=%d, initialized=%d, splashPipeline=%p)\n",
               rainEnabled_, rain_.initialized, (void*)rain_.splashPipeline);
        fflush(stdout);
    }
    if (!rainEnabled_ || !rain_.initialized || !rain_.splashPipeline) {
        if (callCount == 1) {
            printf("renderSplashes: early return (checks failed)\n");
            fflush(stdout);
        }
        return;
    }

    if (callCount == 1) {
        printf("renderSplashes: starting render\n");
        fflush(stdout);
    }
    auto& r = rain_;

    struct SplashParams {
        glm::mat4 viewProj;
        glm::vec4 cameraPos;
        glm::vec4 timeParams;  // x = time, y = spriteSize, z = sheetWidth, w = sheetHeight
    };

    // Update params buffer
    if (callCount == 1) {
        printf("renderSplashes: creating params buffer\n");
        fflush(stdout);
    }
    BufferWithMemory paramsBuffer{};
    size_t paramsSize = sizeof(SplashParams);
    if (createBuffer(paramsBuffer,
                    static_cast<VkDeviceSize>(paramsSize),
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    true)) {
        if (callCount == 1) {
            printf("renderSplashes: params buffer created\n");
            fflush(stdout);
        }
        if (paramsBuffer.mapped) {
            if (callCount == 1) {
                printf("renderSplashes: copying params to buffer\n");
                fflush(stdout);
            }
            SplashParams params{};
            params.viewProj = proj * view;
            params.cameraPos = glm::vec4(cameraPos_, 1.0f);
            params.timeParams = glm::vec4(time_, 0.2f, 4.0f, 4.0f);  // 4x4 sprite sheet
            std::memcpy(paramsBuffer.mapped, &params, sizeof(params));
            if (callCount == 1) {
                printf("renderSplashes: params copied\n");
                fflush(stdout);
            }
        }
    }

    // Update descriptor set
    if (callCount == 1) {
        printf("renderSplashes: checking params buffer (%p)\n", (void*)paramsBuffer.buffer);
        fflush(stdout);
    }
    if (paramsBuffer.buffer != VK_NULL_HANDLE) {
        if (callCount == 1) {
            printf("renderSplashes: updating descriptor set\n");
            fflush(stdout);
        }
        VkDescriptorBufferInfo paramsInfo{};
        paramsInfo.buffer = paramsBuffer.buffer;
        paramsInfo.offset = 0;
        paramsInfo.range = VK_WHOLE_SIZE;

        VkDescriptorBufferInfo splashInfo{};
        splashInfo.buffer = r.splashBuffer.buffer;
        splashInfo.offset = 0;
        splashInfo.range = VK_WHOLE_SIZE;

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = r.splashDescriptorSet;
        writes[0].dstBinding = 0;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &paramsInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = r.splashDescriptorSet;
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].descriptorCount = 1;
        writes[1].pBufferInfo = &splashInfo;

        if (callCount == 1) {
            printf("renderSplashes: calling vkUpdateDescriptorSets (2 writes)\n");
            fflush(stdout);
        }
        vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
        if (callCount == 1) {
            printf("renderSplashes: descriptor set updated\n");
            fflush(stdout);
        }
    }

    // Update permanent image descriptor set
    if (callCount == 1) {
        printf("renderSplashes: checking sprite sheet view (%p), sampler (%p), imageSet (%p)\n",
               (void*)r.splashSpriteSheetView, (void*)textureSampler_, (void*)r.splashImageDescriptorSet);
        fflush(stdout);
    }
    if (r.splashSpriteSheetView && textureSampler_ != VK_NULL_HANDLE && r.splashImageDescriptorSet != VK_NULL_HANDLE) {
        if (callCount == 1) {
            printf("renderSplashes: updating permanent image descriptor set\n");
            fflush(stdout);
        }
        VkDescriptorImageInfo imageInfo{};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = r.splashSpriteSheetView;
        imageInfo.sampler = textureSampler_;

        VkWriteDescriptorSet imageWrite{};
        imageWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        imageWrite.dstSet = r.splashImageDescriptorSet;
        imageWrite.dstBinding = 0;
        imageWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imageWrite.descriptorCount = 1;
        imageWrite.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(device_, 1, &imageWrite, 0, nullptr);
        if (callCount == 1) {
            printf("renderSplashes: image descriptor set updated\n");
            fflush(stdout);
        }

        if (callCount == 1) {
            printf("renderSplashes: binding pipeline and descriptor sets\n");
            fflush(stdout);
        }
        // Render
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.splashPipeline);
        if (callCount == 1) {
            printf("renderSplashes: pipeline bound\n");
            fflush(stdout);
        }
        VkDescriptorSet sets[2] = {r.splashDescriptorSet, r.splashImageDescriptorSet};
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.splashPipelineLayout, 0, 2, sets, 0, nullptr);
        if (callCount == 1) {
            printf("renderSplashes: descriptor sets bound\n");
            fflush(stdout);
        }
        if (callCount == 1) {
            printf("renderSplashes: binding vertex buffer (buffer=%p)\n", (void*)r.quadVertexBuffer);
            fflush(stdout);
        }
        VkDeviceSize offsets[1] = {0};
        vkCmdBindVertexBuffers(cmd, 0, 1, &r.quadVertexBuffer, offsets);
        if (callCount == 1) {
            printf("renderSplashes: vertex buffer bound, drawing (6 vertices, 512 instances)\n");
            fflush(stdout);
        }
        vkCmdDraw(cmd, 6, 512, 0, 0);  // 6 vertices per quad, max 512 splashes
        if (callCount == 1) {
            printf("renderSplashes: draw complete\n");
            fflush(stdout);
        }
    }

    if (callCount == 1) {
        printf("renderSplashes: cleaning up params buffer\n");
        fflush(stdout);
    }
    // Cleanup params buffer
    destroyBuffer(paramsBuffer);
    if (callCount == 1) {
        printf("renderSplashes: complete\n");
        fflush(stdout);
    }
}

} // namespace pcengine
