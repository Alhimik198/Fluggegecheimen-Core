#pragma once

namespace Fluggegecheimen::Engine
{
    // Renderer::End hook used by every build (it was part of the settings panel before, so a build without the
    // panel never read meshes back from the GPU and never freed the buffers of removed pieces).
    class RenderHook
    {
    public:
        using FrameCallback = void (*)();

        // onFrame (optional): called after the engine's own work, e.g. to draw a settings panel
        static bool Install(FrameCallback onFrame = nullptr);
    };
}
