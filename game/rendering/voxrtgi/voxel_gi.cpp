#include "voxel_gi.hpp"
#include "components/3d/lights/directional_light_component.hpp"
#include "components/3d/moving_model_component.hpp"
#include "components/3d/scene_component.hpp"
#include "components/3d/shadow_map_component.hpp"
#include "game.hpp"
#include "rendering/rendering_system.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace val_cg {
    using namespace val_cg::math;

    namespace {
        constexpr char LIGHTING_SHADER[]   = "./shaders/metal/voxrtgi/lighting.metal";
        constexpr char DEBUG_SHADER[]      = "./shaders/metal/voxrtgi/debug.metal";
        constexpr char NORMALS_SHADER[]    = "./shaders/metal/voxrtgi/triangle_normals.metal";
        constexpr char VOXELIZE_SHADER[]   = "./shaders/metal/voxrtgi/voxelize.metal";
        constexpr char PRECOMPUTE_SHADER[] = "./shaders/metal/voxrtgi/precompute.metal";
        constexpr char LIT_SHADER[]        = "./shaders/metal/voxrtgi/lit.metal";
        constexpr char TAG_SHADER[]        = "./shaders/metal/voxrtgi/tag.metal";
        constexpr char UPDATE_SHADER[]     = "./shaders/metal/voxrtgi/update.metal";

        // Indirect arguments in listArgs, see ResetLists in tag.metal. Uints per list, and where those of the dragon start.
        constexpr unsigned LIST_ARGS = 18, DYNAMIC_ARGS = 18, NEAR_ARGS = 36;   // same in common.h
        // Bytes from the start of a list: 0 = one thread per ray, then one per voxel, then all rays of the fresh ones
        constexpr unsigned VOXEL_ARGS = 6 * sizeof(unsigned), FRESH_ARGS = 12 * sizeof(unsigned);

        constexpr unsigned MASK_STATIC = 1, MASK_DYNAMIC = 2;   // same in common.h

        constexpr unsigned VERTEX_STRIDE = sizeof(SceneComponent::Vertex);
        static_assert(VERTEX_STRIDE == sizeof(PhongVertex));

        // Cosine-distributed directions around +z from the first Sobol points.
        // Every aligned block of 16, 32 or 64 covers the hemisphere evenly on its own.
        std::vector<Vector3> CosineDirections(unsigned count) {
            std::vector<Vector3> dirs;
            for (unsigned i = 0; i < count; i++)
            {
                unsigned x = 0xd8f16adf, y = 0xcd613e30;   // fixed random XOR, keeps the points off the grid lines
                unsigned vx = 1u << 31, vy = 1u << 31;
                for (unsigned bits = i; bits; bits >>= 1, vx >>= 1, vy ^= vy >> 1)
                    if (bits & 1) { x ^= vx; y ^= vy; }
                const float u = x / 4294967296.f, angle = 2.f * PI * (y / 4294967296.f);
                dirs.push_back({std::sqrt(u) * std::cos(angle), std::sqrt(u) * std::sin(angle), std::sqrt(1.f - u)});
            }
            return dirs;
        }
    }

    VoxelGI::VoxelGI(Game* game, SceneComponent* scene, std::vector<MovingModelComponent*> models, DirectionalLightComponent* sun)
        : game(game), scene(scene), sun(sun) {
        if (models.size() > MAX_DYNAMIC) throw std::runtime_error("too many moving objects");
        for (auto* model : models) movers.push_back({model});
    }

    void VoxelGI::Initialize() {
        auto* dev = game->GetDevice();
        paramsCB = dev->CreateBuffer({rhi::BufferType::Constant, sizeof(Params), /*dynamic*/true});

        rhi::PipelineDesc pd;
        pd.vs = dev->CreateShader(LIGHTING_SHADER, "LightingVS", rhi::ShaderStage::Vertex);
        pd.ps = dev->CreateShader(LIGHTING_SHADER, "LightingPS", rhi::ShaderStage::Pixel);
        pd.raster.cull      = rhi::CullMode::None;
        pd.depth.depthTest  = false;
        pd.depth.depthWrite = false;
        pd.depthFormat      = rhi::TextureFormat::None;
        lightingPipe = dev->CreatePipeline(pd);
        pd.ps = dev->CreateShader(DEBUG_SHADER, "DebugPS", rhi::ShaderStage::Pixel);
        debugPipe = dev->CreatePipeline(pd);
        if (const char* v = std::getenv("VAL_GI_VIEW")) view = static_cast<unsigned>(std::atoi(v));
        if (const char* v = std::getenv("VAL_GI"))       enabled   = std::atoi(v) != 0;
        if (const char* v = std::getenv("VAL_GI_WHITE")) whiteTest = std::atoi(v) != 0;
        if (const char* v = std::getenv("VAL_GI_SKY"))   skyLight  = std::atoi(v) != 0;
        if (const char* v = std::getenv("VAL_GI_RAYS"))  raysPerFrame = static_cast<unsigned>(std::atoi(v));
        if (raysPerFrame != 128 && raysPerFrame != 64 && raysPerFrame != 32 && raysPerFrame != 16)
            throw std::runtime_error("VAL_GI_RAYS must be 128, 64, 32 or 16");

        size_t before = dev->AllocatedBytes();
        auto addMemory = [&](const char* name) {
            const size_t now = dev->AllocatedBytes();
            memory.push_back({name, now - before});
            before = now;
        };
        staticBLAS = CreateBLAS(*scene);
        for (Mover& m : movers)
        {
            for (const Mover& other : movers)   // copies of a model share its buffers
                if (other.blas && other.model->VertexBuffer() == m.model->VertexBuffer()) m.blas = other.blas;
            if (!m.blas) m.blas = CreateBLAS(*m.model);
            m.box = m.model->LocalBounds();
        }
        tlas = dev->CreateTLAS(1 + MAX_DYNAMIC);
        addMemory("ray scene (BLAS, TLAS)");

        if (const char* v = std::getenv("VAL_GI_VOXELS")) gridSize = static_cast<unsigned>(std::atoi(v));
        if (gridSize < 8 || gridSize > 256) throw std::runtime_error("VAL_GI_VOXELS must be 8 to 256");
        dispatchCB = dev->CreateBuffer({rhi::BufferType::Constant, sizeof(unsigned), /*dynamic*/true});
        VoxelizeStatic();
        addMemory("voxel grid, load buffers");
        CacheStaticRays();
        addMemory("street ray cache");
        CreateIrradiance();
        addMemory("light in the voxels");
    }

    rhi::GpuBuffer* VoxelGI::CreateGpuBuffer(size_t count, unsigned stride) {
        rhi::BufferDesc bd;
        bd.type            = rhi::BufferType::Structured;
        bd.byteWidth       = count * stride;
        bd.structureStride = stride;
        bd.uav             = true;
        bd.gpuOnly         = true;
        return game->GetDevice()->CreateBuffer(bd);
    }

    rhi::GpuBuffer* VoxelGI::CreateReadback(size_t bytes) {
        rhi::BufferDesc bd;
        bd.type      = rhi::BufferType::Structured;
        bd.byteWidth = bytes;
        bd.readback  = true;
        return game->GetDevice()->CreateBuffer(bd);
    }

    void VoxelGI::VoxelizeStatic() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const unsigned triangles = scene->IndexCount() / 3;

        // A cube around the street with 0.5% margin on each side
        const BoundingBox& box = scene->Bounds();
        const float half = std::max({box.Extents.x, box.Extents.y, box.Extents.z}) * 1.01f;
        voxelSize = 2.f * half / static_cast<float>(gridSize);
        gridMin   = Vector3(box.Center) - Vector3(half);
        UpdateParams();
        cmd->SetConstantBuffer(CS, 0, paramsCB);
        cmd->SetConstantBuffer(CS, 1, dispatchCB);
        cmd->SetBufferSRV(CS, 0, scene->VertexBuffer());
        cmd->SetBufferSRV(CS, 1, scene->IndexBuffer());

        cmd->TimeMark("load");

        // 1. Mark the voxels that contain geometry
        const size_t cells = size_t(gridSize) * gridSize * gridSize;
        rhi::GpuBuffer* occupied = CreateGpuBuffer(cells, sizeof(unsigned));
        cmd->SetComputeShader(dev->CreateShader(VOXELIZE_SHADER, "MarkVoxels", CS));
        cmd->SetComputeUAV(0, occupied);
        cmd->DispatchThreads(triangles, 1, 1, 64, 1, 1);
        cmd->TimeMark("mark voxels");

        // 2. Number them, on the CPU: the order is the same in every run
        rhi::GpuBuffer* staging = CreateReadback(cells * sizeof(unsigned));
        cmd->CopyBuffer(staging, occupied);
        std::vector<unsigned> index(cells), voxels;
        staging->Readback(index.data(), cells * sizeof(unsigned));
        for (size_t i = 0; i < cells; i++)
        {
            if (!index[i]) { index[i] = 0xFFFFFFFF; continue; }
            index[i] = static_cast<unsigned>(voxels.size());
            voxels.push_back(static_cast<unsigned>(i % gridSize | (i / gridSize % gridSize) << 8 |
                                                   (i / gridSize / gridSize) << 16));
        }
        voxelCount = static_cast<unsigned>(voxels.size());
        std::cout << "[gi] " << gridSize << "^3 voxels of " << voxelSize << " units, " << voxelCount << " occupied\n";

        rhi::BufferDesc bd;
        bd.type            = rhi::BufferType::Structured;
        bd.structureStride = sizeof(unsigned);
        bd.byteWidth       = index.size() * sizeof(unsigned);
        staticIndex  = dev->CreateBuffer(bd, index.data());
        bd.byteWidth       = voxels.size() * sizeof(unsigned);
        staticVoxels = dev->CreateBuffer(bd, voxels.data());

        cmd->TimeMark("cpu");   // the GPU waits while the CPU numbers voxels and records the rest

        // 3. Colour of each triangle, one dispatch per texture
        rhi::GpuBuffer* triangleColors = CreateGpuBuffer(triangles, sizeof(unsigned));
        cmd->SetComputeShader(dev->CreateShader(VOXELIZE_SHADER, "TriangleColors", CS));
        cmd->SetSampler(CS, 0, dev->CreateSampler({}));
        cmd->SetComputeUAV(0, triangleColors);
        for (const auto& sub : scene->Submeshes())
        {
            const unsigned first = sub.firstIndex / 3;
            dispatchCB->Update(&first, sizeof(first));
            cmd->SetTexture(CS, 0, scene->ColorTexture(sub));
            cmd->DispatchThreads(sub.indexCount / 3, 1, 1, 64, 1, 1);
        }

        // 4. Average them per voxel, weighted by area
        rhi::GpuBuffer* sums = CreateGpuBuffer(voxelCount, sizeof(Float4));
        cmd->SetComputeShader(dev->CreateShader(VOXELIZE_SHADER, "AddColors", CS));
        cmd->SetBufferSRV(CS, 2, triangleColors);
        cmd->SetBufferSRV(CS, 3, staticIndex);
        cmd->SetComputeUAV(0, sums);
        cmd->DispatchThreads(triangles, 1, 1, 64, 1, 1);

        staticColors = CreateGpuBuffer(voxelCount, sizeof(unsigned));
        cmd->SetComputeShader(dev->CreateShader(VOXELIZE_SHADER, "AverageColors", CS));
        cmd->SetBufferSRV(CS, 0, sums);
        cmd->SetComputeUAV(0, staticColors);
        cmd->DispatchThreads(voxelCount, 1, 1, 64, 1, 1);
        cmd->UnbindComputeUAVs(0, 1);
        cmd->UnbindTextures(CS, 0, 4);
        cmd->TimeMark("voxel colours");
    }

    void VoxelGI::CacheStaticRays() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();

        // The same directions for each face, turned towards +x -x +y -y +z -z
        std::vector<Float4> directions;
        const auto local = CosineDirections(RAYS);
        for (unsigned face = 0; face < FACES; face++)
        {
            const unsigned axis = face / 2;
            for (const Vector3& d : local)
            {
                float v[3];
                v[axis]           = face % 2 ? -d.z : d.z;
                v[(axis + 1) % 3] = d.x;
                v[(axis + 2) % 3] = d.y;
                directions.push_back({v[0], v[1], v[2], 0.f});
            }
        }
        rhi::BufferDesc bd;
        bd.type            = rhi::BufferType::Structured;
        bd.structureStride = sizeof(Float4);
        bd.byteWidth       = directions.size() * sizeof(Float4);
        rayDirections = dev->CreateBuffer(bd, directions.data());
        staticRays    = CreateGpuBuffer(size_t(voxelCount) * FACES * RAYS, sizeof(unsigned));

        UpdateParams();
        BuildScene();
        cmd->TimeMark("tlas");
        cmd->SetComputeShader(dev->CreateShader(PRECOMPUTE_SHADER, "CacheRays", CS));
        cmd->SetAccelerationStructure(CS, 0, tlas);
        cmd->SetBufferSRV(CS, 1, staticVoxels);
        cmd->SetBufferSRV(CS, 2, rayDirections);
        cmd->SetComputeUAV(0, staticRays);
        cmd->DispatchThreads(RAYS, FACES, voxelCount, RAYS, 1, 1);   // 62M rays at 128^3 take 60 ms
        cmd->UnbindComputeUAVs(0, 1);
        cmd->UnbindTextures(CS, 0, 3);
        cmd->TimeMark("ray cache");
    }

    rhi::GpuAccelerationStructure* VoxelGI::CreateBLAS(const LitMeshComponent& mesh) {
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const unsigned triangles = mesh.IndexCount() / 3;

        rhi::GpuBuffer* normals = CreateGpuBuffer(triangles, sizeof(unsigned));

        cmd->SetComputeShader(dev->CreateShader(NORMALS_SHADER, "TriangleNormals", rhi::ShaderStage::Compute));
        cmd->SetBufferSRV(rhi::ShaderStage::Compute, 0, mesh.VertexBuffer());
        cmd->SetBufferSRV(rhi::ShaderStage::Compute, 1, mesh.IndexBuffer());
        cmd->SetComputeUAV(0, normals);
        cmd->DispatchThreads(triangles, 1, 1, 64, 1, 1);
        cmd->UnbindComputeUAVs(0, 1);
        cmd->UnbindTextures(rhi::ShaderStage::Compute, 0, 2);

        rhi::GeometryDesc gd;
        gd.vertices        = mesh.VertexBuffer();
        gd.vertexStride    = VERTEX_STRIDE;
        gd.indices         = mesh.IndexBuffer();
        gd.triangleCount   = triangles;
        gd.primitiveData   = normals;
        gd.primitiveStride = sizeof(unsigned);
        return dev->CreateBLAS(gd);
    }

    void VoxelGI::BuildScene() {
        std::vector<Matrix> worlds{scene->GetWorldMatrix()};
        for (const Mover* m : visible) worlds.push_back(m->model->GetWorldMatrix());
        std::vector<rhi::InstanceDesc> instances{{staticBLAS, &worlds[0]._11, MASK_STATIC}};
        for (size_t i = 0; i < visible.size(); i++) instances.push_back({visible[i]->blas, &worlds[i + 1]._11, MASK_DYNAMIC});
        game->GetCommandList()->BuildTLAS(tlas, instances.data(), static_cast<unsigned>(instances.size()));
    }

    void VoxelGI::UpdateParams() {
        const auto cam = game->GetCameraData();
        const auto pos = game->GetCamera()->GetPosition();
        const auto* shadows = game->GetShadowManager();
        const LightData light = sun->GetLightData();

        Params p{};
        p.invViewProj = (cam.viewMatrix * cam.projMatrix).Invert().Transpose();
        p.view        = cam.viewMatrix.Transpose();
        for (int i = 0; i < 3; i++) p.lightViewProj[i] = shadows->GetLightVPs()[i].Transpose();
        const float* splits = shadows->GetCascadeSplits();
        p.cascadeSplits = {splits[0], splits[1], splits[2], 0.f};
        p.cameraPos     = {pos.x, pos.y, pos.z, 1.f};
        p.sunDir        = light.dirOrPos;
        p.sunColor      = light.color;
        p.skyColor      = {skyColor.x, skyColor.y, skyColor.z, 0.f};
        p.width         = static_cast<unsigned>(game->GetWidth());
        p.height        = static_cast<unsigned>(game->GetHeight());
        p.sceneId       = static_cast<unsigned>(scene->objectId);
        p.debugView     = view;
        p.grid          = {gridMin.x, gridMin.y, gridMin.z, voxelSize};
        p.gridSize      = gridSize;
        p.rayStart      = 0.5f * std::sqrt(3.f) * voxelSize;   // half a voxel diagonal (D19)
        p.rayLength     = std::sqrt(3.f) * voxelSize * static_cast<float>(gridSize);
        p.frame         = frame;
        p.blend         = 1.f - std::pow(1.f - 0.03f, game->GetDeltaTime() * 60.f);   // 3% per frame at 60 fps (D9)
        p.giOff         = !enabled;
        p.whiteTest     = whiteTest;
        p.skyLight      = skyLight;
        p.raysPerFrame  = raysPerFrame;
        visible.clear();
        for (const Mover& m : movers)
        {
            if (!m.model->visible) continue;
            const Matrix world = m.model->GetWorldMatrix();
            BoundingBox box;
            m.box.Transform(box, world);
            const Vector3 center = box.Center, extents = Vector3(box.Extents) + Vector3(0.01f);   // a bit bigger, against rounding
            p.dynamics[visible.size()] = {
                .world  = world.Transpose(),
                .color  = m.model->DiffuseColor(),
                .boxMin = {center.x - extents.x, center.y - extents.y, center.z - extents.z, 0.f},
                .boxMax = {center.x + extents.x, center.y + extents.y, center.z + extents.z, 0.f},
            };
            visible.push_back(&m);
        }
        p.dynamicCount = static_cast<unsigned>(visible.size());
        paramsCB->Update(&p, sizeof(p));
    }

    void VoxelGI::UpdateIrradiance() {
        auto* cmd = game->GetCommandList();
        frame++;
        UpdateParams();
        BuildScene();
        cmd->TimeMark("tlas");
        if (!enabled) return;
        cmd->SetConstantBuffer(rhi::ShaderStage::Compute, 0, paramsCB);
        cmd->SetConstantBuffer(rhi::ShaderStage::Compute, 1, dispatchCB);
        VoxelizeDynamic();
        cmd->TimeMark("voxelize dragon");
        FindLitVoxels();
        cmd->TimeMark("lit test");
        TagVisibleVoxels();
        cmd->TimeMark("visible voxels");
        UpdateVoxels();
        FilterVoxels();
        cmd->TimeMark("filter");
        PrintCounts();
        DumpIrradiance();
    }

    void VoxelGI::CreateIrradiance() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        staticLight = CreateGpuBuffer(voxelCount, sizeof(unsigned));
        sunBlocked  = CreateGpuBuffer(voxelCount, sizeof(unsigned));
        const size_t cells = size_t(gridSize) * gridSize * gridSize;
        dragonState = CreateGpuBuffer(cells, sizeof(unsigned));
        dragonList  = CreateGpuBuffer(MAX_DRAGON_VOXELS, sizeof(unsigned));
        dragonSeen  = CreateGpuBuffer(cells, sizeof(unsigned));
        dragonSlots = CreateGpuBuffer(cells, 2 * sizeof(unsigned short));
        lastHistory = CreateGpuBuffer(MAX_DRAGON_VOXELS * FACES, sizeof(Float4));
        listArgs    = CreateGpuBuffer(3 * LIST_ARGS, sizeof(unsigned));
        dynamics.args = DYNAMIC_ARGS * sizeof(unsigned);

        rhi::TextureDesc td;
        td.width  = td.height = static_cast<int>(gridSize);
        td.depth  = static_cast<int>(gridSize * FACES);
        td.format = rhi::TextureFormat::RGBA16_FLOAT;
        td.usage  = rhi::TextureUsage::ShaderResource | rhi::TextureUsage::Storage;
        cmd->SetComputeShader(dev->CreateShader(UPDATE_SHADER, "ClearIrradiance", CS));
        for (VoxelSet* set : {&statics, &dynamics})
        {
            const size_t count = set == &statics ? voxelCount : MAX_DRAGON_VOXELS;
            set->lastFrame  = CreateGpuBuffer(set == &statics ? voxelCount : cells, sizeof(unsigned));
            set->list       = CreateGpuBuffer(count, sizeof(unsigned));
            set->freshList  = CreateGpuBuffer(count, sizeof(unsigned));
            set->history    = CreateGpuBuffer(count * FACES, sizeof(Float4));
            set->irradiance = dev->CreateTexture(td);
            cmd->SetTexture(CS, 0, set->irradiance);
            cmd->DispatchThreads(gridSize, gridSize, gridSize * FACES, 8, 8, 4);
        }
    }

    void VoxelGI::VoxelizeDynamic() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        cmd->SetComputeShader(dev->CreateShader(TAG_SHADER, "ResetLists", CS));
        cmd->SetComputeUAV(0, listArgs);
        cmd->DispatchThreads(3 * LIST_ARGS, 1, 1, 3 * LIST_ARGS, 1, 1);

        cmd->SetComputeShader(dev->CreateShader(VOXELIZE_SHADER, "VoxelizeDynamic", CS));
        cmd->SetComputeUAV(0, dragonState);
        cmd->SetComputeUAV(1, dragonList);
        cmd->SetComputeUAV(2, listArgs);
        for (unsigned i = 0; i < visible.size(); i++)
        {
            const auto* model = visible[i]->model;
            dispatchCB->Update(&i, sizeof(i));
            cmd->SetBufferSRV(CS, 0, model->VertexBuffer());
            cmd->SetBufferSRV(CS, 1, model->IndexBuffer());
            cmd->DispatchThreads(model->IndexCount() / 3, 1, 1, 64, 1, 1);
        }
        cmd->UnbindComputeUAVs(0, 3);
    }

    void VoxelGI::FindLitVoxels() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        cmd->SetAccelerationStructure(CS, 0, tlas);
        cmd->SetBufferSRV(CS, 1, staticVoxels);
        const Float4 sunDir = sun->GetLightData().dirOrPos;
        if (sunDir.x != cachedSun.x || sunDir.y != cachedSun.y || sunDir.z != cachedSun.z)   // also true in the first frame
        {
            cachedSun = sunDir;
            cmd->SetComputeShader(dev->CreateShader(LIT_SHADER, "CacheSunRays", CS));
            cmd->SetComputeUAV(0, sunBlocked);
            cmd->DispatchThreads(voxelCount, 1, 1, 64, 1, 1);
        }

        cmd->SetComputeShader(dev->CreateShader(LIT_SHADER, "LitStatic", CS));
        cmd->SetBufferSRV(CS, 2, staticColors);
        cmd->SetBufferSRV(CS, 3, sunBlocked);
        cmd->SetComputeUAV(0, staticLight);
        cmd->DispatchThreads(voxelCount, 1, 1, 64, 1, 1);

        cmd->SetComputeShader(dev->CreateShader(LIT_SHADER, "LitDynamic", CS));
        cmd->SetBufferSRV(CS, 1, dragonList);
        cmd->SetComputeUAV(0, dragonState);
        cmd->DispatchThreadsIndirect(listArgs, NEAR_ARGS * sizeof(unsigned) + VOXEL_ARGS);
    }

    void VoxelGI::TagVisibleVoxels() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        cmd->SetComputeShader(dev->CreateShader(TAG_SHADER, "TagVisible", CS));
        cmd->SetBufferSRV(CS, 0, staticIndex);
        cmd->SetTexture(CS, 0, dev->GetDepthTexture());
        cmd->SetTexture(CS, 1, game->GetRenderingSystem()->GetGBuffer().ObjectId());
        cmd->SetComputeUAV(0, listArgs);
        cmd->SetComputeUAV(1, statics.lastFrame);
        cmd->SetComputeUAV(2, statics.list);
        cmd->SetComputeUAV(3, statics.freshList);
        cmd->SetComputeUAV(4, dragonSeen);
        cmd->DispatchThreads(game->GetWidth(), game->GetHeight(), 1, 8, 8, 1);

        cmd->SetComputeShader(dev->CreateShader(TAG_SHADER, "TagDragon", CS));
        cmd->SetBufferSRV(CS, 0, dragonList);
        cmd->SetBufferSRV(CS, 1, dragonSeen);
        cmd->SetComputeUAV(1, dynamics.lastFrame);
        cmd->SetComputeUAV(2, dynamics.list);
        cmd->SetComputeUAV(3, dynamics.freshList);
        cmd->SetComputeUAV(4, dragonSlots);
        cmd->DispatchThreadsIndirect(listArgs, NEAR_ARGS * sizeof(unsigned) + VOXEL_ARGS);
        cmd->UnbindComputeUAVs(0, 5);
    }

    void VoxelGI::CastRays(const VoxelSet& set) {
        auto* cmd = game->GetCommandList();
        cmd->SetBufferSRV(rhi::ShaderStage::Compute, 1, set.list);
        cmd->DispatchThreadsIndirect(listArgs, set.args);
        if (raysPerFrame == RAYS) return;
        cmd->SetBufferSRV(rhi::ShaderStage::Compute, 1, set.freshList);   // once more with all rays, overwrites them
        cmd->DispatchThreadsIndirect(listArgs, set.args + FRESH_ARGS);
    }

    void VoxelGI::UpdateVoxels() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        cmd->SetAccelerationStructure(CS, 0, tlas);
        cmd->SetBufferSRV(CS, 2, staticVoxels);
        cmd->SetBufferSRV(CS, 3, rayDirections);
        cmd->SetBufferSRV(CS, 4, staticRays);
        cmd->SetBufferSRV(CS, 5, staticIndex);
        cmd->SetBufferSRV(CS, 6, staticLight);
        cmd->SetBufferSRV(CS, 7, dragonState);
        cmd->SetComputeShader(dev->CreateShader(UPDATE_SHADER, "UpdateStatic", CS));
        cmd->SetComputeUAV(0, statics.history);
        CastRays(statics);
        cmd->TimeMark("update static");

        cmd->SetComputeShader(dev->CreateShader(UPDATE_SHADER, "UpdateDynamic", CS));
        std::swap(dynamics.history, lastHistory);
        cmd->SetBufferSRV(CS, 2, dragonSlots);
        cmd->SetBufferSRV(CS, 4, lastHistory);
        cmd->SetComputeUAV(0, dynamics.history);
        CastRays(dynamics);
        cmd->TimeMark("update dynamic");
        cmd->UnbindComputeUAVs(0, 1);
        cmd->UnbindTextures(CS, 0, 8);
    }

    void VoxelGI::FilterVoxels() {
        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* cmd = game->GetCommandList();
        cmd->SetComputeShader(game->GetDevice()->CreateShader(UPDATE_SHADER, "FilterVoxels", CS));
        cmd->SetBufferSRV(CS, 1, staticIndex);
        cmd->SetBufferSRV(CS, 2, staticVoxels);
        cmd->SetBufferSRV(CS, 5, dragonSlots);
        for (const VoxelSet* set : {&statics, &dynamics})
        {
            const unsigned isDynamic = set == &dynamics;
            dispatchCB->Update(&isDynamic, sizeof(isDynamic));
            cmd->SetBufferSRV(CS, 0, set->list);
            cmd->SetBufferSRV(CS, 3, set->history);
            cmd->SetBufferSRV(CS, 4, set->lastFrame);
            cmd->SetTexture(CS, 0, set->irradiance);
            cmd->DispatchThreadsIndirect(listArgs, set->args + VOXEL_ARGS);
        }
        cmd->UnbindTextures(CS, 0, 6);
    }

    // VAL_GI_COUNTS=1: length of the voxel lists in every frame. Waits for the GPU.
    void VoxelGI::PrintCounts() {
        static const char* counts = std::getenv("VAL_GI_COUNTS");
        if (!counts) return;
        unsigned args[3 * LIST_ARGS];
        if (!argsStaging) argsStaging = CreateReadback(sizeof(args));
        game->GetCommandList()->CopyBuffer(argsStaging, listArgs);
        argsStaging->Readback(args, sizeof(args));
        const unsigned* dragon = args + DYNAMIC_ARGS;
        std::cout << "[gi] frame " << frame - 2 << ": street " << args[2] << " voxels, " << args[14] << " fresh, dragon "
                  << dragon[2] << " voxels, " << dragon[14] << " fresh, " << args[NEAR_ARGS + 6] << " near the dragon\n";
    }

    // VAL_GI_DUMP=name: irradiance of every pixel as float4 in name_<frame>.f32, from frame VAL_SCREENSHOT_FRAME on.
    void VoxelGI::DumpIrradiance() {
        static const char* name  = std::getenv("VAL_GI_DUMP");
        static const char* start = std::getenv("VAL_SCREENSHOT_FRAME");
        const unsigned index = frame - 2;   // counts from 0 like the screenshots
        if (!name || index < static_cast<unsigned>(start ? std::atoi(start) : 60)) return;

        constexpr auto CS = rhi::ShaderStage::Compute;
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const auto& gbuffer = game->GetRenderingSystem()->GetGBuffer();
        const size_t pixels = size_t(game->GetWidth()) * game->GetHeight();
        if (!dump)
        {
            dump        = CreateGpuBuffer(pixels, sizeof(Float4));
            dumpStaging = CreateReadback(pixels * sizeof(Float4));
        }
        cmd->SetComputeShader(dev->CreateShader(DEBUG_SHADER, "DumpIrradiance", CS));
        cmd->SetAccelerationStructure(CS, 0, tlas);
        cmd->SetBufferSRV(CS, 1, staticIndex);
        cmd->SetBufferSRV(CS, 2, staticColors);
        cmd->SetComputeUAV(0, dump);
        cmd->SetTexture(CS, 1, gbuffer.Normal());
        cmd->SetTexture(CS, 2, dev->GetDepthTexture());
        cmd->SetTexture(CS, 6, gbuffer.ObjectId());
        cmd->SetTexture(CS, 7, statics.irradiance);
        cmd->SetTexture(CS, 8, dynamics.irradiance);
        cmd->DispatchThreads(game->GetWidth(), game->GetHeight(), 1, 8, 8, 1);
        cmd->CopyBuffer(dumpStaging, dump);
        cmd->UnbindComputeUAVs(0, 1);
        cmd->UnbindTextures(CS, 0, 9);

        std::vector<Float4> data(pixels);
        dumpStaging->Readback(data.data(), pixels * sizeof(Float4));
        std::ofstream(std::string(name) + "_" + std::to_string(index) + ".f32", std::ios::binary)
            .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(pixels * sizeof(Float4)));
    }

    void VoxelGI::Lighting() {
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const auto& gbuffer = game->GetRenderingSystem()->GetGBuffer();
        auto* shadows = game->GetShadowManager();

        rhi::GpuRenderTarget* bb = dev->GetBackbuffer();
        cmd->SetRenderTargets(&bb, 1, nullptr);
        cmd->SetViewport(0.f, 0.f, static_cast<float>(game->GetWidth()), static_cast<float>(game->GetHeight()));
        const bool debug = view != 0 && (view < 9 || view > 11);
        cmd->SetPipeline(debug ? debugPipe : lightingPipe);
        if (debug)
        {
            cmd->SetAccelerationStructure(rhi::ShaderStage::Pixel, 0, tlas);
            cmd->SetBufferSRV(rhi::ShaderStage::Pixel, 1, staticIndex);
            cmd->SetBufferSRV(rhi::ShaderStage::Pixel, 2, staticColors);
            cmd->SetBufferSRV(rhi::ShaderStage::Pixel, 3, staticRays);
            cmd->SetBufferSRV(rhi::ShaderStage::Pixel, 4, staticLight);
            cmd->SetBufferSRV(rhi::ShaderStage::Pixel, 5, dragonState);
        }
        cmd->SetConstantBuffer(rhi::ShaderStage::Pixel, 0, paramsCB);
        cmd->SetTexture(rhi::ShaderStage::Pixel, 0, gbuffer.DiffuseSpec());
        cmd->SetTexture(rhi::ShaderStage::Pixel, 1, gbuffer.Normal());
        cmd->SetTexture(rhi::ShaderStage::Pixel, 2, dev->GetDepthTexture());
        shadows->BindShadowSRVsDeferred(cmd, 3);
        cmd->SetTexture(rhi::ShaderStage::Pixel, 6, gbuffer.ObjectId());
        cmd->SetTexture(rhi::ShaderStage::Pixel, 7, statics.irradiance);
        cmd->SetTexture(rhi::ShaderStage::Pixel, 8, dynamics.irradiance);
        cmd->SetSampler(rhi::ShaderStage::Pixel, 0, shadows->GetShadowSampler());
        cmd->Draw(3);
        cmd->UnbindTextures(rhi::ShaderStage::Pixel, 0, 9);
    }
}
