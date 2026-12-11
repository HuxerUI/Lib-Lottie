#include "frame_presenter.h"

#include <huxerui/windows/external_texture.h>

namespace huxerui::lottie::detail {
namespace {

class WindowsPresenter final : public FramePresenter {
public:
  explicit WindowsPresenter(Size size) : texture_(std::make_shared<windows::D3D11Texture>(size)) {}
  std::shared_ptr<ExternalTexture> Texture() const override { return texture_; }

  void Publish(const FrameBuffer& frame) override {
    std::lock_guard lock(*frame->device_mutex);
    texture_->Publish({frame->texture.get()});
  }

  void Finish() noexcept override { texture_->Finish(); }

private:
  std::shared_ptr<windows::D3D11Texture> texture_;
};

} // namespace

void InstallFramePresentation(ApplicationContext&) {}
std::unique_ptr<FramePresenter> CreateFramePresenter(Size size) { return std::make_unique<WindowsPresenter>(size); }

} // namespace huxerui::lottie::detail
