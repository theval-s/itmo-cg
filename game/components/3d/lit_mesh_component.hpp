#pragma once
#include "mesh_component.hpp"
#include "common_structs.h"
#include "rhi/graphics_device.hpp"

namespace val_cg {
    // Base for any opaque mesh that participates in Phong lighting and CSM shadows.
    // Uses virtual inheritance so subclasses can combine it with ModelComponent
    // (both share MeshComponent) without a diamond ambiguity.
class LitMeshComponent : virtual public MeshComponent {
    public:
        explicit LitMeshComponent(Game* game);

        // Called by ShadowMapComponent during the depth pass.
        // Assumes the shadow pipeline and per-object depth CB are already bound.
        virtual void DrawDepth(rhi::CommandList* cmd);

        // Called by RenderingSystem during the geometry pass.
        // Assumes the G-buffer pipeline is already bound.
        virtual void DrawDeferred(rhi::CommandList* cmd, rhi::GpuBuffer* gbufferCB);

        // Returns true for components that also bind a texture in DrawDeferred().
        virtual bool IsTextured() const { return false; }

        bool IsDeferred() const override { return true; }

        rhi::GpuBuffer* VertexBuffer() const { return vb; }
        rhi::GpuBuffer* IndexBuffer()  const { return ib; }
        unsigned IndexCount() const { return static_cast<unsigned>(indices.size()); }
        math::BoundingBox LocalBounds() const {   // around the vertices, without the world matrix
            math::BoundingBox box;   // points holds position and colour in turn
            math::BoundingBox::CreateFromPoints(box, points.size() / 2, reinterpret_cast<const math::Float3*>(points.data()), 2 * sizeof(math::Float4));
            return box;
        }
        const math::Float4& DiffuseColor() const { return cbData.matDiffuse; }   // the same goes into the G-buffer

    protected:
        // Creates phongCB. Call once from Initialize().
        void InitLitBuffers();

        // Fills phongCB from current game state (lights, camera, world matrix) and binds to b0.
        void BindPhongCB(const math::Matrix& worldMat);

        // Binds shadow resources (b1, t0-t2, s0). Falls back to ShadowMapComponent::BindDisabled if no shadow manager.
        void BindShadow();

        PhongCBData     cbData{};
        rhi::GpuBuffer* phongCB        = nullptr;
    };
}
