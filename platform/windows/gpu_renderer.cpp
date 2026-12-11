#include "gpu_renderer.h"

#include <windows.h>
#include <GL/gl.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <thorvg.h>
#include <stdexcept>

namespace huxerui::lottie::detail {
namespace {

using Microsoft::WRL::ComPtr;

constexpr GLenum framebuffer = 0x8D40;
constexpr GLenum read_framebuffer = 0x8CA8;
constexpr GLenum draw_framebuffer = 0x8CA9;
constexpr GLenum color_attachment = 0x8CE0;
constexpr GLenum framebuffer_complete = 0x8CD5;
constexpr GLenum write_discard = 0x0002; // WGL_ACCESS_WRITE_DISCARD_NV

void Require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

template <class Function>
Function LoadFunction(const char* name) {
  const auto address = wglGetProcAddress(name);
  const auto value = reinterpret_cast<std::uintptr_t>(address);
  if (value <= 3 || value == UINTPTR_MAX) {
    throw std::runtime_error(std::string("Lottie requires OpenGL/D3D11 interop: missing ") + name);
  }
  return reinterpret_cast<Function>(address);
}

HWND CreateContextWindow() {
  constexpr wchar_t class_name[] = L"HuxerUI.LibLottie.OpenGL";
  const auto instance = GetModuleHandleW(nullptr);
  static const ATOM window_class = [&] {
    WNDCLASSW descriptor{};
    descriptor.style = CS_OWNDC;
    descriptor.lpfnWndProc = DefWindowProcW;
    descriptor.hInstance = instance;
    descriptor.lpszClassName = class_name;
    return RegisterClassW(&descriptor);
  }();
  Require(window_class != 0, "Cannot register the Lottie OpenGL window class");
  return CreateWindowExW(0, class_name, L"", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, instance, nullptr);
}

} // namespace

struct GpuContext::Impl {
  HWND window = nullptr;
  HDC dc = nullptr;
  HGLRC gl_context = nullptr;
  ComPtr<ID3D11Device> device;
  HANDLE interop = nullptr;
  std::shared_ptr<std::mutex> device_mutex = std::make_shared<std::mutex>();

  using Framebuffers = void (WINAPI*)(GLsizei, GLuint*);
  using DeleteFramebuffers = void (WINAPI*)(GLsizei, const GLuint*);
  using BindFramebuffer = void (WINAPI*)(GLenum, GLuint);
  using FramebufferTexture = void (WINAPI*)(GLenum, GLenum, GLenum, GLuint, GLint);
  using CheckFramebuffer = GLenum (WINAPI*)(GLenum);
  using Blit = void (WINAPI*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
  using OpenInterop = HANDLE (WINAPI*)(void*);
  using CloseInterop = BOOL (WINAPI*)(HANDLE);
  using RegisterTexture = HANDLE (WINAPI*)(HANDLE, void*, GLuint, GLenum, GLenum);
  using UnregisterTexture = BOOL (WINAPI*)(HANDLE, HANDLE);
  using AccessTexture = BOOL (WINAPI*)(HANDLE, GLint, HANDLE*);

  Framebuffers gen_framebuffers = nullptr;
  DeleteFramebuffers delete_framebuffers = nullptr;
  BindFramebuffer bind_framebuffer = nullptr;
  FramebufferTexture framebuffer_texture = nullptr;
  CheckFramebuffer check_framebuffer = nullptr;
  Blit blit = nullptr;
  CloseInterop close_interop = nullptr;
  RegisterTexture register_texture = nullptr;
  UnregisterTexture unregister_texture = nullptr;
  AccessTexture lock_texture = nullptr;
  AccessTexture unlock_texture = nullptr;

  void Initialize() {
    window = CreateContextWindow();
    Require(window != nullptr, "Cannot create the Lottie OpenGL window");
    dc = GetDC(window);
    Require(dc != nullptr, "Cannot acquire the Lottie OpenGL window DC");
    PIXELFORMATDESCRIPTOR format{};
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 32;
    format.cAlphaBits = 8;
    const auto index = ChoosePixelFormat(dc, &format);
    Require(index && SetPixelFormat(dc, index, &format), "Cannot set the Lottie OpenGL pixel format");
    gl_context = wglCreateContext(dc);
    Require(gl_context && wglMakeCurrent(dc, gl_context), "Cannot create the Lottie OpenGL context");

    gen_framebuffers = LoadFunction<Framebuffers>("glGenFramebuffers");
    delete_framebuffers = LoadFunction<DeleteFramebuffers>("glDeleteFramebuffers");
    bind_framebuffer = LoadFunction<BindFramebuffer>("glBindFramebuffer");
    framebuffer_texture = LoadFunction<FramebufferTexture>("glFramebufferTexture2D");
    check_framebuffer = LoadFunction<CheckFramebuffer>("glCheckFramebufferStatus");
    blit = LoadFunction<Blit>("glBlitFramebuffer");
    const auto open_interop = LoadFunction<OpenInterop>("wglDXOpenDeviceNV");
    close_interop = LoadFunction<CloseInterop>("wglDXCloseDeviceNV");
    register_texture = LoadFunction<RegisterTexture>("wglDXRegisterObjectNV");
    unregister_texture = LoadFunction<UnregisterTexture>("wglDXUnregisterObjectNV");
    lock_texture = LoadFunction<AccessTexture>("wglDXLockObjectsNV");
    unlock_texture = LoadFunction<AccessTexture>("wglDXUnlockObjectsNV");

    // Use the same default hardware adapter as the HuxerUI window renderer.
    Require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr)),
            "Cannot create the Lottie D3D11 device");
    interop = open_interop(device.Get());
    Require(interop != nullptr, "The default Windows adapter cannot share D3D11 textures with OpenGL");
  }

  ~Impl() {
    if (interop) close_interop(interop);
    if (gl_context) {
      if (wglGetCurrentContext() == gl_context) wglMakeCurrent(nullptr, nullptr);
      wglDeleteContext(gl_context);
    }
    if (dc) ReleaseDC(window, dc);
    if (window) DestroyWindow(window);
  }
};

GpuContext::GpuContext() : impl_(std::make_unique<Impl>()) { impl_->Initialize(); }
GpuContext::~GpuContext() = default;

struct GpuTarget::Impl {
  GpuContext::Impl& context;
  std::uint32_t width;
  std::uint32_t height;
  GLuint render_fbo = 0;
  GLuint shared_fbo = 0;
  GLuint render_texture = 0;
  GLuint shared_texture = 0;
  HANDLE registration = nullptr;
  bool locked = false;
  FrameBuffer frame;

  Impl(GpuContext::Impl& context, std::uint32_t width, std::uint32_t height)
      : context(context), width(width), height(height) {}

  void Lock() {
    Require(context.lock_texture(context.interop, 1, &registration), "Cannot lock the Lottie D3D11 texture");
    locked = true;
  }

  void Unlock() {
    Require(context.unlock_texture(context.interop, 1, &registration), "Cannot unlock the Lottie D3D11 texture");
    locked = false;
  }

  void Attach(GLuint fbo, GLuint texture) {
    context.bind_framebuffer(framebuffer, fbo);
    context.framebuffer_texture(framebuffer, color_attachment, GL_TEXTURE_2D, texture, 0);
    Require(context.check_framebuffer(framebuffer) == framebuffer_complete, "Incomplete Lottie OpenGL framebuffer");
  }

  void Initialize() {
    const std::lock_guard lock(*context.device_mutex);
    context.gen_framebuffers(1, &render_fbo);
    context.gen_framebuffers(1, &shared_fbo);
    glGenTextures(1, &render_texture);
    glGenTextures(1, &shared_texture);
    Require(render_fbo && shared_fbo && render_texture && shared_texture, "Cannot allocate Lottie OpenGL textures");
    glBindTexture(GL_TEXTURE_2D, render_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    Attach(render_fbo, render_texture);

    D3D11_TEXTURE2D_DESC descriptor{};
    descriptor.Width = width;
    descriptor.Height = height;
    descriptor.MipLevels = 1;
    descriptor.ArraySize = 1;
    descriptor.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    descriptor.SampleDesc.Count = 1;
    descriptor.Usage = D3D11_USAGE_DEFAULT;
    descriptor.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    Require(SUCCEEDED(context.device->CreateTexture2D(&descriptor, nullptr, texture.GetAddressOf())),
            "Cannot allocate the Lottie D3D11 texture");
    auto owned = std::shared_ptr<ID3D11Texture2D>(texture.Detach(), [](ID3D11Texture2D* value) { value->Release(); });
    frame = std::make_shared<GpuFrame>(GpuFrame{std::move(owned), context.device_mutex});
    registration = context.register_texture(context.interop, frame->texture.get(), shared_texture, GL_TEXTURE_2D,
                                             write_discard);
    Require(registration != nullptr, "Cannot register the Lottie D3D11 texture with OpenGL");
    Lock();
    Attach(shared_fbo, shared_texture);
    Unlock();
    Require(glGetError() == GL_NO_ERROR, "Cannot configure the Lottie OpenGL framebuffers");
  }

  ~Impl() {
    const std::lock_guard lock(*context.device_mutex);
    if (locked) context.unlock_texture(context.interop, 1, &registration);
    if (registration) context.unregister_texture(context.interop, registration);
    context.delete_framebuffers(1, &shared_fbo);
    context.delete_framebuffers(1, &render_fbo);
    glDeleteTextures(1, &shared_texture);
    glDeleteTextures(1, &render_texture);
  }
};

GpuTarget::GpuTarget(GpuContext& context, std::uint32_t width, std::uint32_t height)
    : impl_(std::make_unique<Impl>(*context.impl_, width, height)) {
  impl_->Initialize();
}

GpuTarget::~GpuTarget() = default;

void GpuTarget::Bind(tvg::GlCanvas& canvas) {
  auto& target = *impl_;
  auto& context = target.context;
  Require(canvas.target(nullptr, context.dc, context.gl_context, target.render_fbo, target.width, target.height,
                        tvg::ColorSpace::ABGR8888S) == tvg::Result::Success,
          "Cannot bind the Lottie OpenGL framebuffer");
}

FrameBuffer GpuTarget::CopyToD3D11() {
  auto& target = *impl_;
  auto& context = target.context;
  const std::lock_guard lock(*context.device_mutex);
  target.Lock();
  context.bind_framebuffer(read_framebuffer, target.render_fbo);
  context.bind_framebuffer(draw_framebuffer, target.shared_fbo);
  // Publish the top-down rows required by HuxerUI's D3D11 texture.
  context.blit(0, 0, target.width, target.height, 0, target.height, target.width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  target.Unlock();
  Require(glGetError() == GL_NO_ERROR, "Cannot copy the Lottie frame to D3D11");
  return target.frame;
}

} // namespace huxerui::lottie::detail
