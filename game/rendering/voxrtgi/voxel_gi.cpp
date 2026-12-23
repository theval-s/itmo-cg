#include "voxel_gi.hpp"
#include "components/3d/lights/directional_light_component.hpp"
#include "components/3d/lit_model_component.hpp"
#include "components/3d/scene_component.hpp"
#include "components/3d/shadow_map_component.hpp"
#include "game.hpp"
#include "rendering/rendering_system.hpp"
#include <cstdlib>

namespace val_cg {
    using namespace val_cg::math;

    namespace {
        constexpr char LIGHTING_SHADER[] = "./shaders/metal/voxrtgi/lighting.metal";
        constexpr char DEBUG_SHADER[]    = "./shaders/metal/voxrtgi/debug.metal";
        constexpr char NORMALS_SHADER[]  = "./shaders/metal/voxrtgi/triangle_normals.metal";

        constexpr unsigned MASK_STATIC = 1, MASK_DYNAMIC = 2;   // same in common.h

        constexpr unsigned VERTEX_STRIDE = sizeof(SceneComponent::Vertex);
        static_assert(VERTEX_STRIDE == sizeof(PhongVertex));
    }

    VoxelGI::VoxelGI(Game* game, SceneComponent* scene, LitModelComponent* dynamicModel, DirectionalLightComponent* sun)
        : game(game), scene(scene), dynamicModel(dynamicModel), sun(sun) {}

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

        staticBLAS  = CreateBLAS(*scene);
        dynamicBLAS = CreateBLAS(*dynamicModel);
        tlas        = dev->CreateTLAS(2);
    }

    rhi::GpuAccelerationStructure* VoxelGI::CreateBLAS(const LitMeshComponent& mesh) {
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const unsigned triangles = mesh.IndexCount() / 3;

        rhi::BufferDesc bd;
        bd.type            = rhi::BufferType::Structured;
        bd.byteWidth       = triangles * sizeof(unsigned);
        bd.structureStride = sizeof(unsigned);
        bd.uav             = true;
        bd.gpuOnly         = true;
        rhi::GpuBuffer* normals = dev->CreateBuffer(bd);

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
        const Matrix staticWorld = scene->GetWorldMatrix(), dynamicWorld = dynamicModel->GetWorldMatrix();
        const rhi::InstanceDesc instances[] = {
            {staticBLAS,  &staticWorld._11,  MASK_STATIC},
            {dynamicBLAS, &dynamicWorld._11, MASK_DYNAMIC},
        };
        game->GetCommandList()->BuildTLAS(tlas, instances, 2);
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
        paramsCB->Update(&p, sizeof(p));
    }

    void VoxelGI::Lighting() {
        auto* dev = game->GetDevice();
        auto* cmd = game->GetCommandList();
        const auto& gbuffer = game->GetRenderingSystem()->GetGBuffer();
        auto* shadows = game->GetShadowManager();
        UpdateParams();
        BuildScene();
        cmd->TimeMark("tlas");

        rhi::GpuRenderTarget* bb = dev->GetBackbuffer();
        cmd->SetRenderTargets(&bb, 1, nullptr);
        cmd->SetViewport(0.f, 0.f, static_cast<float>(game->GetWidth()), static_cast<float>(game->GetHeight()));
        cmd->SetPipeline(view == 0 ? lightingPipe : debugPipe);
        cmd->SetAccelerationStructure(rhi::ShaderStage::Pixel, 0, tlas);
        cmd->SetConstantBuffer(rhi::ShaderStage::Pixel, 0, paramsCB);
        cmd->SetTexture(rhi::ShaderStage::Pixel, 0, gbuffer.DiffuseSpec());
        cmd->SetTexture(rhi::ShaderStage::Pixel, 1, gbuffer.Normal());
        cmd->SetTexture(rhi::ShaderStage::Pixel, 2, dev->GetDepthTexture());
        shadows->BindShadowSRVsDeferred(cmd, 3);
        cmd->SetTexture(rhi::ShaderStage::Pixel, 6, gbuffer.ObjectId());
        cmd->SetSampler(rhi::ShaderStage::Pixel, 0, shadows->GetShadowSampler());
        cmd->Draw(3);
        cmd->UnbindTextures(rhi::ShaderStage::Pixel, 0, 7);
    }
}
