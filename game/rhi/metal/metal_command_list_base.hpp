//
// Metal backend
//
#pragma once
#include "../command_list.hpp"

namespace val_cg::rhi::metal {

    class MetalCommandListBase : public CommandList {
    public:
        // Present: finish the frame, present the drawable, commit.
        virtual void EndFrame() = 0;
        // Readback: commit what's recorded, block until the GPU is done, continue the frame.
        virtual void SubmitAndWait() = 0;
    };

}
