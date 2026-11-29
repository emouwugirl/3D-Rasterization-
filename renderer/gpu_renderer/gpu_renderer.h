#pragma once

#include <memory>

#include "renderer.h"

namespace rasty {

class GpuRenderer final : public Renderer {
 public:
  GpuRenderer();
  ~GpuRenderer() override;

  FrameBuffer render(const Mesh& mesh, const RenderSettings& settings) const override;

  // A model owned by the viewer stays on the device across frames. Its contents must stay immutable.
  FrameBuffer render_cached(const std::shared_ptr<const Mesh>& mesh, const RenderSettings& settings) const;

 private:
  FrameBuffer render_frame(const Mesh& mesh, const RenderSettings& settings,
                           const std::shared_ptr<const Mesh>& cache_key) const;

  struct Scratch;
  std::unique_ptr<Scratch> scratch_;
};

} 
