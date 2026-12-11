#pragma once

#include "backend.h"

namespace tvg {
struct GlCanvas;
}

namespace huxerui::lottie::detail {

/// Owns the graphics context on the backend queue. Destroy all canvases and targets before the context.
class GpuContext final {
public:
  GpuContext();
  ~GpuContext();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  friend class GpuTarget;
};

class GpuTarget final {
public:
  GpuTarget(GpuContext& context, std::uint32_t width, std::uint32_t height);
  ~GpuTarget();
  void Bind(tvg::GlCanvas& canvas);
  FrameBuffer CopyToD3D11();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace huxerui::lottie::detail
