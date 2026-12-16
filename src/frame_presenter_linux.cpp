#if defined(__linux__) && !defined(__ANDROID__)

#include "frame_presenter.h"

#include <huxerui/linux/external_texture.h>
#include <bit>
#include <span>

namespace huxerui::lottie::detail {
namespace {

class LinuxPresenter final : public FramePresenter {
public:
  explicit LinuxPresenter(Size size) : texture_(std::make_shared<linux::PixelTexture>(size)) {}
  std::shared_ptr<ExternalTexture> Texture() const override { return texture_; }

  void Publish(const PixelBuffer& frame) override {
    static_assert(std::endian::native == std::endian::little);
    texture_->Publish({
        .pixel_width = static_cast<int>(frame->width),
        .pixel_height = static_cast<int>(frame->height),
        .bytes_per_row = std::size_t(frame->width) * 4,
        .format = linux::PixelFormat::Rgba8888,
        .pixels = std::as_bytes(frame->Pixels()),
    });
  }

  void Finish() noexcept override { texture_->Finish(); }

private:
  std::shared_ptr<linux::PixelTexture> texture_;
};

} // namespace

void InstallFramePresentation(ApplicationContext&) {}
std::unique_ptr<FramePresenter> CreateFramePresenter(Size size) { return std::make_unique<LinuxPresenter>(size); }

} // namespace huxerui::lottie::detail

#endif
