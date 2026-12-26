#include "backend.h"
#include "work_queue.h"
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
#include "gpu_renderer.h"
#endif

#include <thorvg.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace huxerui::lottie::detail {
namespace {

void Check(tvg::Result result, const char* operation) {
  if (result != tvg::Result::Success) {
    throw std::runtime_error(std::string(operation) + ": ThorVG result " + std::to_string(static_cast<int>(result)));
  }
}

class Animation {
public:
  explicit Animation(const std::string& json) {
    if (json.empty() || json.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::runtime_error("Lottie JSON is empty or too large");
    }
    animation_.reset(tvg::Animation::gen());
    if (!animation_) throw std::runtime_error("Cannot allocate ThorVG animation");
    auto* picture = animation_->picture();
    Check(picture->load(json.data(), static_cast<std::uint32_t>(json.size()), "lottie", nullptr, true), "Load JSON");
    Check(picture->size(&metadata.size.width, &metadata.size.height), "Read size");
    const double frames = animation_->totalFrame();
    metadata.duration = animation_->duration();
    if (!std::isfinite(frames) || frames < 1 || frames > std::numeric_limits<std::uint32_t>::max() ||
        !std::isfinite(metadata.duration) || metadata.duration <= 0 ||
        !std::isfinite(metadata.size.width) || metadata.size.width <= 0 ||
        !std::isfinite(metadata.size.height) || metadata.size.height <= 0) {
      throw std::runtime_error("Lottie has invalid duration, frame count, or dimensions");
    }
    metadata.frames = static_cast<std::uint32_t>(frames);
#ifndef HUXERUI_LOTTIE_WINDOWS_GPU
    canvas_.reset(tvg::SwCanvas::gen());
    AttachPicture();
#endif
  }

  FrameBuffer Render(const RenderRequest& request
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
                     , std::unique_ptr<GpuContext>& context
#endif
  ) {
    if (!request.width || !request.height || request.width > 2048 || request.height > 2048) {
      throw std::invalid_argument("Lottie raster dimensions must be in [1, 2048]");
    }
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
    if (!context) context = std::make_unique<GpuContext>();
    if (!canvas_) {
      canvas_.reset(tvg::GlCanvas::gen());
      AttachPicture();
    }
    if (width_ != request.width || height_ != request.height) {
      auto target = std::make_unique<GpuTarget>(*context, request.width, request.height);
      target->Bind(*canvas_);
      Fit(request);
      target_ = std::move(target);
      width_ = request.width;
      height_ = request.height;
    }
    Draw(request.frame);
    return target_->CopyToD3D11();
#else
    // draw(true) clears the complete target; value-initializing these pixels would clear them twice.
    auto pixels = std::make_unique_for_overwrite<std::uint32_t[]>(std::size_t(request.width) * request.height);
    Fit(request);
    const auto colorspace = request.alpha == PixelAlpha::Premultiplied
        ? tvg::ColorSpace::ABGR8888 : tvg::ColorSpace::ABGR8888S;
    Check(canvas_->target(pixels.get(), request.width, request.width, request.height, colorspace), "Set target");
    Draw(request.frame);
    return std::make_shared<PixelFrame>(PixelFrame{request.width, request.height, std::move(pixels), request.alpha});
#endif
  }

  LottieMetadata metadata;

private:
  void AttachPicture() {
    if (!canvas_) throw std::runtime_error("Cannot allocate the ThorVG rendering canvas");
    Check(canvas_->add(animation_->picture()), "Attach picture");
  }

  void Fit(const RenderRequest& request) {
    const float scale = std::min(request.width / metadata.size.width, request.height / metadata.size.height);
    const tvg::Matrix matrix{scale, 0, (request.width - metadata.size.width * scale) * 0.5F,
                             0, scale, (request.height - metadata.size.height * scale) * 0.5F,
                             0, 0, 1};
    Check(animation_->picture()->transform(matrix), "Fit picture");
  }

  void Draw(std::uint32_t frame) {
    const auto result = animation_->frame(static_cast<float>(std::min(frame, metadata.frames - 1)));
    if (result != tvg::Result::InsufficientCondition) Check(result, "Seek");
    Check(canvas_->update(), "Update");
    Check(canvas_->draw(true), "Draw");
    Check(canvas_->sync(), "Synchronize");
  }

  std::unique_ptr<tvg::Animation> animation_;
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::unique_ptr<GpuTarget> target_;
  std::unique_ptr<tvg::GlCanvas> canvas_;
#else
  std::unique_ptr<tvg::SwCanvas> canvas_;
#endif
};

} // namespace

struct Backend::Impl {
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
  std::unique_ptr<GpuContext> graphics;
#endif
  std::unordered_map<std::uint64_t, std::unique_ptr<Animation>> animations;
  std::string initialization_error;
  bool initialized = false;
  WorkQueue queue{
      [this] {
        initialized = tvg::Initializer::init(0) == tvg::Result::Success;
        if (!initialized) initialization_error = "Cannot initialize ThorVG";
      },
      [this] {
        animations.clear();
        if (initialized) tvg::Initializer::term();
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
        graphics.reset();
#endif
      }};
};

Backend::Backend() : impl_(std::make_unique<Impl>()) {}
Backend::~Backend() = default;
std::uint64_t Backend::Allocate() { return ++next_id_; }

void Backend::Load(std::uint64_t id, LoadSource source, std::shared_ptr<std::atomic_bool> alive,
                   TaskScope tasks, std::function<void(LoadResult)> callback) {
  impl_->queue.Submit([impl = impl_.get(), id, source, alive, tasks, callback = std::move(callback)] {
    if (!alive->load()) return;
    LoadResult result;
    std::string json;
    try {
      if (const auto* asset = std::get_if<RawAsset>(&source)) {
        if (!asset->HasValue()) throw std::runtime_error("Lottie resource is empty");
        json = asset->ReadString(false);
      } else {
        auto read = std::get<File>(source).ReadBytes();
        if (!read.Succeeded()) throw std::runtime_error("Cannot read Lottie file: " + read.Error().message);
        const auto& bytes = read.Value();
        if (!bytes.empty()) json.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      }
    } catch (const std::exception& error) {
      result.failure = LottieError{LottieError::Stage::Resource, error.what()};
    }
    if (!result.failure && alive->load()) {
      try {
        if (!impl->initialization_error.empty()) throw std::runtime_error(impl->initialization_error);
        auto animation = std::make_unique<Animation>(json);
        result.metadata = animation->metadata;
        impl->animations[id] = std::move(animation);
      } catch (const std::exception& error) {
        result.failure = LottieError{LottieError::Stage::Decode, error.what()};
      }
    }
    if (alive->load()) tasks.Post([callback, result] { callback(result); });
  });
}

void Backend::Render(std::uint64_t id, RenderRequest request, std::shared_ptr<std::atomic_bool> alive,
                     TaskScope tasks, std::function<void(RenderResult)> callback) {
  impl_->queue.Submit([impl = impl_.get(), id, request, alive, tasks, callback = std::move(callback)] {
    if (!alive->load()) return;
    RenderResult result{.request = request};
    try {
      const auto found = impl->animations.find(id);
      if (found == impl->animations.end()) throw std::runtime_error("Lottie animation is no longer loaded");
#ifdef HUXERUI_LOTTIE_WINDOWS_GPU
      result.frame = found->second->Render(request, impl->graphics);
#else
      result.frame = found->second->Render(request);
#endif
    } catch (const std::exception& error) {
      result.failure = LottieError{LottieError::Stage::Render, error.what()};
    }
    if (alive->load()) tasks.Post([callback, result] { callback(result); });
  });
}

void Backend::Release(std::uint64_t id) {
  impl_->queue.Submit([impl = impl_.get(), id] { impl->animations.erase(id); });
}

} // namespace huxerui::lottie::detail
