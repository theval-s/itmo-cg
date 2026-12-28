#pragma once
#include "lit_mesh_component.hpp"
#include <string>
#include <vector>

namespace val_cg {
    // A large static scene (Bistro, Sponza): one vertex/index buffer, one submesh per material.
    // The first load goes through Assimp and is slow; the result is kept in a binary cache.
    class SceneComponent : public LitMeshComponent {
    public:
        // Same 32-byte stride and position offset as PhongVertex: the GI reads both the same way.
        struct Vertex {
            math::Float3 position;
            math::Float3 normal;
            math::Float2 uv;
        };
        struct Submesh {
            unsigned firstIndex = 0;
            unsigned indexCount = 0;
            int      material   = 0;
        };

        // `scale` goes into the vertices and so into the cache: delete the cache file after changing it.
        SceneComponent(Game* game, const std::string& modelPath, const std::string& textureDir,
                       const std::string& cachePath, float scale = 1.f);

        void Initialize() override;
        void Update(float) override {}
        void Draw() override {}
        void DrawDepth(rhi::CommandList* cmd) override;
        void DrawDeferred(rhi::CommandList* cmd, rhi::GpuBuffer* gbufferCB) override;

        const std::vector<Submesh>& Submeshes() const { return submeshes; }
        rhi::GpuTexture* ColorTexture(const Submesh& s) const { return materials[s.material].texture; }
        const math::BoundingBox& Bounds() const { return bounds; }

    private:
        struct Material {
            std::string      textureFile;
            bool             alphaTest = false;   // leaves: cut out by the texture's alpha
            rhi::GpuTexture* texture   = nullptr;
        };

        bool ReadCache(const std::string& path);
        void WriteCache(const std::string& path) const;
        void Import(const std::string& modelPath, float scale);
        rhi::GpuTexture* LoadTexture(const std::string& path) const;   // nullptr if it can't be read

        std::string           textureDir;
        std::vector<Vertex>   vertices;
        std::vector<Submesh>  submeshes;
        std::vector<Material> materials;
        math::BoundingBox     bounds;

        rhi::GpuPipeline* opaquePipe    = nullptr;
        rhi::GpuPipeline* alphaTestPipe = nullptr;
        rhi::GpuPipeline* shadowPipe    = nullptr;
        rhi::GpuSampler*  sampler       = nullptr;
    };
}
