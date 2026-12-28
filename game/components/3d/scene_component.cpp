#include "scene_component.hpp"
#include "game.hpp"
#include "rendering/gbuffer.hpp"
#include "shadow_map_component.hpp"
#include "utils/dds_loader.hpp"
#include "utils/image_loader.hpp"
#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace val_cg {
    using namespace val_cg::math;

    namespace {
        constexpr char SCENE_GBUFFER_SHADER[] = "./shaders/metal/voxrtgi/scene_gbuffer.metal";
        constexpr std::uint32_t CACHE_MAGIC   = 0x31435356;   // "VSC1"

        template <typename T>
        void WriteVector(std::ofstream& f, const std::vector<T>& v) {
            const std::uint64_t n = v.size();
            f.write(reinterpret_cast<const char*>(&n), sizeof(n));
            f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(n * sizeof(T)));
        }

        template <typename T>
        bool ReadVector(std::ifstream& f, std::vector<T>& v) {
            std::uint64_t n = 0;
            if (!f.read(reinterpret_cast<char*>(&n), sizeof(n))) return false;
            v.resize(n);
            return bool(f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(n * sizeof(T))));
        }
    }

    SceneComponent::SceneComponent(Game* game, const std::string& modelPath, const std::string& textureDir,
                                   const std::string& cachePath, float scale)
        : MeshComponent(game), LitMeshComponent(game), textureDir(textureDir)
    {
        if (!ReadCache(cachePath))
        {
            std::cout << "[scene] importing " << modelPath << " (slow, only once)\n";
            Import(modelPath, scale);
            WriteCache(cachePath);
        }
        BoundingBox::CreateFromPoints(bounds, vertices.size(), &vertices[0].position, sizeof(Vertex));
        worldMatrix = Matrix::Identity;
        std::cout << "[scene] " << vertices.size() << " vertices, " << indices.size() / 3 << " triangles, "
                  << submeshes.size() << " submeshes\n";
    }

    void SceneComponent::Import(const std::string& modelPath, float scale) {
        Assimp::Importer importer;
        const aiScene* scene = importer.ReadFile(modelPath,
            aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_PreTransformVertices |
            aiProcess_FlipUVs | aiProcess_GenSmoothNormals);
        if (!scene || !scene->HasMeshes())
            throw std::runtime_error("failed to load " + modelPath + ": " + importer.GetErrorString());

        points.clear();
        indices.clear();
        for (unsigned i = 0; i < scene->mNumMaterials; i++)
        {
            Material mat;
            const std::string name = scene->mMaterials[i]->GetName().C_Str();
            mat.alphaTest = name.find("Foliage") != std::string::npos || name.find("MASKED") != std::string::npos;
            if (aiString mode; scene->mMaterials[i]->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS)
                mat.alphaTest = mode == aiString("MASK");
            aiString file;
            if (scene->mMaterials[i]->GetTexture(aiTextureType_DIFFUSE, 0, &file) == AI_SUCCESS)
            {
                // the .mtl says X_BaseColor.dds, the file is X.dds
                mat.textureFile = file.C_Str();
                if (const auto at = mat.textureFile.find("_BaseColor"); at != std::string::npos)
                    mat.textureFile.erase(at, 10);
            }
            materials.push_back(mat);
        }

        for (unsigned m = 0; m < scene->mNumMeshes; m++)
        {
            const aiMesh* mesh = scene->mMeshes[m];
            const int base = static_cast<int>(vertices.size());
            for (unsigned i = 0; i < mesh->mNumVertices; i++)
            {
                const auto& p = mesh->mVertices[i];
                const auto& n = mesh->mNormals[i];
                const Float2 uv = mesh->HasTextureCoords(0)
                    ? Float2{mesh->mTextureCoords[0][i].x, mesh->mTextureCoords[0][i].y} : Float2{0.f, 0.f};
                vertices.push_back({{p.x * scale, p.y * scale, p.z * scale}, {n.x, n.y, n.z}, uv});
            }
            Submesh sub;
            sub.firstIndex = static_cast<unsigned>(indices.size());
            sub.material   = static_cast<int>(mesh->mMaterialIndex);
            for (unsigned i = 0; i < mesh->mNumFaces; i++)
            {
                if (mesh->mFaces[i].mNumIndices != 3) continue;
                for (int k = 0; k < 3; k++) indices.push_back(base + static_cast<int>(mesh->mFaces[i].mIndices[k]));
            }
            sub.indexCount = static_cast<unsigned>(indices.size()) - sub.firstIndex;
            if (sub.indexCount > 0) submeshes.push_back(sub);
        }
    }

    bool SceneComponent::ReadCache(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        std::uint32_t magic = 0, count = 0;
        if (!f.read(reinterpret_cast<char*>(&magic), sizeof(magic)) || magic != CACHE_MAGIC) return false;
        if (!ReadVector(f, vertices) || !ReadVector(f, indices) || !ReadVector(f, submeshes)) return false;
        f.read(reinterpret_cast<char*>(&count), sizeof(count));
        materials.resize(count);
        for (Material& mat : materials)
        {
            std::vector<char> name, alpha;
            if (!ReadVector(f, name) || !ReadVector(f, alpha)) return false;
            mat.textureFile.assign(name.begin(), name.end());
            mat.alphaTest = alpha.at(0) != 0;
        }
        return true;
    }

    void SceneComponent::WriteCache(const std::string& path) const {
        std::ofstream f(path, std::ios::binary);
        const std::uint32_t count = static_cast<std::uint32_t>(materials.size());
        f.write(reinterpret_cast<const char*>(&CACHE_MAGIC), sizeof(CACHE_MAGIC));
        WriteVector(f, vertices);
        WriteVector(f, indices);
        WriteVector(f, submeshes);
        f.write(reinterpret_cast<const char*>(&count), sizeof(count));
        for (const Material& mat : materials)
        {
            WriteVector(f, std::vector<char>(mat.textureFile.begin(), mat.textureFile.end()));
            WriteVector(f, std::vector<char>{char(mat.alphaTest)});
        }
        if (!f) std::cerr << "[scene] couldn't write the cache " << path << "\n";
    }

    rhi::GpuTexture* SceneComponent::LoadTexture(const std::string& path) const {
        rhi::TextureDesc td;
        if (path.ends_with(".dds"))
        {
            const auto img = image::LoadDdsBC7(path);
            if (img.Empty()) return nullptr;
            td.width       = img.width;
            td.height      = img.height;
            td.mipLevels   = img.mipLevels;
            td.format      = rhi::TextureFormat::BC7_SRGB;
            td.initialData = img.data.data();
            return game->GetDevice()->CreateTexture(td);
        }
        auto img = image::LoadRGBA8(path.c_str());
        if (img.Empty()) return nullptr;
        td.width       = img.width;
        td.height      = img.height;
        td.mipLevels   = image::AddMips(img);
        td.format      = rhi::TextureFormat::RGBA8_SRGB;
        td.initialData = img.pixels.data();
        return game->GetDevice()->CreateTexture(td);
    }

    void SceneComponent::Initialize() {
        auto* dev = game->GetDevice();
        vb = dev->CreateBuffer({rhi::BufferType::Vertex, sizeof(Vertex) * vertices.size()}, vertices.data());
        ib = dev->CreateBuffer({rhi::BufferType::Index, sizeof(int) * indices.size()}, indices.data());

        const unsigned char grey[4] = {150, 150, 150, 255};
        rhi::TextureDesc fallbackDesc;
        fallbackDesc.width = fallbackDesc.height = 1;
        fallbackDesc.initialData = grey;
        rhi::GpuTexture* fallback = dev->CreateTexture(fallbackDesc);

        std::unordered_map<std::string, rhi::GpuTexture*> loaded;
        for (Material& mat : materials)
        {
            mat.texture = fallback;
            if (mat.textureFile.empty()) continue;
            if (const auto it = loaded.find(mat.textureFile); it != loaded.end())
            {
                mat.texture = it->second;
                continue;
            }
            if (auto* texture = LoadTexture(textureDir + "/" + mat.textureFile)) mat.texture = texture;
            loaded[mat.textureFile] = mat.texture;
        }

        rhi::SamplerDesc sd;
        sd.maxAnisotropy = 8;
        sampler = dev->CreateSampler(sd);

        rhi::PipelineDesc pd;
        pd.vs = dev->CreateShader(SCENE_GBUFFER_SHADER, "SceneVS", rhi::ShaderStage::Vertex);
        pd.ps = dev->CreateShader(SCENE_GBUFFER_SHADER, "ScenePS", rhi::ShaderStage::Pixel);
        pd.layout.attributes = {
            {"POSITION", 0, rhi::VertexFormat::Float3},
            {"NORMAL",   0, rhi::VertexFormat::Float3},
            {"TEXCOORD", 0, rhi::VertexFormat::Float2},
        };
        pd.raster.cull = rhi::CullMode::None;
        GBuffer::SetPipelineFormats(pd);
        opaquePipe = dev->CreatePipeline(pd);
        pd.ps = dev->CreateShader(SCENE_GBUFFER_SHADER, "SceneAlphaTestPS", rhi::ShaderStage::Pixel);
        alphaTestPipe = dev->CreatePipeline(pd);

        // Float3 positions: Metal fills in w = 1 for the shared depth shader.
        rhi::PipelineDesc shadow = ShadowMapComponent::DepthPipelineDesc(dev);
        shadow.layout.attributes = {{"POSITION", 0, rhi::VertexFormat::Float3}};
        shadowPipe = dev->CreatePipeline(shadow);
    }

    void SceneComponent::DrawDepth(rhi::CommandList* cmd) {
        cmd->SetPipeline(shadowPipe);
        cmd->SetVertexBuffer(vb, sizeof(Vertex));
        cmd->SetIndexBuffer(ib, rhi::IndexFormat::Uint32);
        cmd->DrawIndexed(static_cast<unsigned>(indices.size()));
    }

    void SceneComponent::DrawDeferred(rhi::CommandList* cmd, rhi::GpuBuffer* gbCB) {
        const auto camData = game->GetCameraData();
        GBufferCBData cb = {};
        cb.worldViewProj = (worldMatrix * camData.viewMatrix * camData.projMatrix).Transpose();
        cb.world         = worldMatrix.Transpose();
        cb.objectId      = {static_cast<float>(objectId), 0.f, 0.f, 0.f};
        gbCB->Update(&cb, sizeof(cb));
        cmd->SetConstantBuffer(rhi::ShaderStage::Vertex, 0, gbCB);
        cmd->SetConstantBuffer(rhi::ShaderStage::Pixel,  0, gbCB);
        cmd->SetVertexBuffer(vb, sizeof(Vertex));
        cmd->SetIndexBuffer(ib, rhi::IndexFormat::Uint32);
        cmd->SetSampler(rhi::ShaderStage::Pixel, 0, sampler);

        // Opaque first: discard in the alpha-tested shader turns off early depth rejection.
        for (const bool alphaTest : {false, true})
        {
            cmd->SetPipeline(alphaTest ? alphaTestPipe : opaquePipe);
            for (const Submesh& sub : submeshes)
            {
                if (materials[sub.material].alphaTest != alphaTest) continue;
                cmd->SetTexture(rhi::ShaderStage::Pixel, 0, materials[sub.material].texture);
                cmd->DrawIndexed(sub.indexCount, sub.firstIndex);
            }
        }
    }
}
