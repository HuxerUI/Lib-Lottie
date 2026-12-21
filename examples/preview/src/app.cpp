#include <huxerui/huxerui.h>
#include <huxerui/lottie.h>
#include <app_resources.h>

#include <array>
#include <chrono>
#include <cmath>
#include <string>

using namespace huxerui;
namespace motion = huxerui::lottie;

namespace {

struct Clip {
  const char* title;
  RawResource source;
};

const std::array clips{
    Clip{"Alpine Express", app::raw::alpine_express_json},
    Clip{"Orbit", app::raw::motion_json},
    Clip{"Bloom", app::raw::bloom_json},
};

// The scene and scrubber share one playhead so a seek also changes the resume position.
Task<void> Advance(State<float> progress, State<bool> playing, State<bool> loop, double duration) {
  using Clock = std::chrono::steady_clock;
  using namespace std::chrono_literals;
  auto previous = Clock::now();
  while (playing.Get()) {
    co_await Delay(16ms);
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double>(now - previous).count();
    previous = now;
    const double next = progress.Get() + elapsed / duration;
    if (next >= 1.0 && !loop.Get()) {
      progress = 1.0F;
      playing = false;
      co_return;
    }
    progress = static_cast<float>(std::fmod(next, 1.0));
  }
}

View App() {
  const auto tasks = UseTaskScope();
  auto selected = UseState(std::size_t{0});
  auto progress = UseState(0.0F);
  auto playing = UseState(true);
  auto loop = UseState(true);
  auto mounted = UseState(true);
  auto duration = UseState(0.0);
  auto error = UseState(std::string{});
  const bool compact = UseViewportClass() == ViewportClass::Compact;
  const bool active = mounted.Get() && playing.Get() && duration.Get() > 0.0 && error->empty() &&
                      UseWindow().LifecycleState() != WindowLifecycleState::Background;
  Lifecycle(
      [=] {
        TaskHandle timer;
        if (active)
          timer = tasks.Launch(Advance(progress, playing, loop, duration.Get()));
        return [timer]() mutable { timer.Cancel(); };
      },
      active, selected.Get(), duration.Get());

  const auto& clip = clips[selected.Get()];
  const bool landscape = selected.Get() == 0;
  const float height = landscape ? (compact ? 186.0F : 352.0F) : 352.0F;
  const auto restart = [progress, playing] {
    progress = 0.0F;
    playing = true;
  };
  View scene = mounted.Get()
                   ? View(motion::Lottie(clip.source, motion::LottieProgress{progress.Get()})
                              .On<motion::LottieEvents::Loaded>(
                                  [duration](const motion::LottieMetadata& info) { duration = info.duration; })
                              .On<motion::LottieEvents::Failed>(
                                  [error](const motion::LottieError& failure) { error = failure.message; })
                              .Key(clip.title))
                   : View(Text("Player unmounted"));
  auto controls =
      Row{Button(playing.Get() ? "Pause" : "Play")
              .OnClick([progress, playing] {
                if (progress.Get() >= 1.0F)
                  progress = 0.0F;
                playing = !playing.Get();
              })
              .With(Frame{.width = 80.0F}),
          Slider(progress)
              .Range(0.0F, 1.0F)
              .OnChanged([progress, playing](float value) {
                playing = false;
                progress = value;
              })
              .With(Grow()),
          Text(std::to_string(static_cast<int>(progress.Get() * 100)) + "%")
              .Style({Font::Monospace(15.0F), Color::Rgb(44, 53, 82)})
              .With(Frame{.width = 44.0F})}
          .With(Spacing(16.0F), Padding(EdgeInsets::Symmetric(18.0F, 14.0F)), CrossAlign(CrossAxisAlignment::Center),
                Enabled{mounted.Get() && duration.Get() > 0 && error->empty()});
  auto options =
      Flow{
          Button("Replay").OnClick(restart).With(Enabled{mounted.Get()}),
          Button(loop.Get() ? "Loop on" : "Loop off").OnClick([loop] { loop = !loop.Get(); }),
          Button("Next clip").OnClick([=] {
            duration = 0.0;
            error = std::string{};
            mounted = true;
            selected = (selected.Get() + 1) % clips.size();
            restart();
          }),
          Button(mounted.Get() ? "Unmount" : "Mount").OnClick([=] {
            duration = 0.0;
            error = std::string{};
            mounted = !mounted.Get();
          }),
      }
          .With(Spacing(8.0F));
  auto panel = Column{Stack{std::move(scene)}.With(Frame{.height = height},
                                                   Align{HorizontalAlignment::Stretch, VerticalAlignment::Stretch}),
                      std::move(controls),
                      Column{Text(error->empty() ? clip.title : error.Get())
                                 .Style({Font::System(16.0F).WithWeight(FontWeight::SemiBold), Color::Rgb(44, 53, 82)}),
                             std::move(options)}
                          .With(Spacing(10.0F), Padding(EdgeInsets::Symmetric(18.0F, 12.0F)))}
                   .With(Frame{.max_width = 760.0F}, CrossAlign(CrossAxisAlignment::Stretch),
                         Background(Color::Rgb(246, 248, 253)));
  return ScrollView(Stack{std::move(panel)}.With(Align{HorizontalAlignment::Center, VerticalAlignment::Start}))
      .With(SafeAreaPadding{}, Background(Color::Rgb(238, 241, 248)));
}
} // namespace

const Application application{App,
                              {
                                  .window = {.title = "Lib-Lottie Preview", .initial_size = {760.0F, 540.0F}},
                                  .application_hooks = {motion::Install},
                              }};