#include "gpu_renderer.h"

#include <cmath>
#include <map>
#include <mutex>
#include <stdexcept>

#include "device_buffer.h"
#include "rasty/bin_format.hpp"
#include "transform.h"
#include "raster.h"
#include "shade.h"

namespace rasty {

struct GpuRenderer::Scratch {
  struct DeviceBuffers {
    gpu::DeviceBuffer<std::uint32_t> pixels;
    gpu::DeviceBuffer<unsigned long long> visibility;
    gpu::DeviceBuffer<Vec3f> positions;
    gpu::DeviceBuffer<Vec3f> normals;
    gpu::DeviceBuffer<Vec3f> colors;
    gpu::DeviceBuffer<Triangle> triangles;
    gpu::DeviceBuffer<pipeline::ScreenVertex> vertices;
    gpu::DeviceBuffer<math::Vec3f> world_normals;
    std::weak_ptr<const Mesh> uploaded_mesh;
  };

  std::mutex mutex;
  std::map<int, DeviceBuffers> devices;
};

GpuRenderer::GpuRenderer() : scratch_(std::make_unique<Scratch>()) {}

GpuRenderer::~GpuRenderer() = default;

FrameBuffer GpuRenderer::render(const Mesh& mesh, const RenderSettings& settings) const {
  return render_frame(mesh, settings, {});
}

FrameBuffer GpuRenderer::render_cached(const std::shared_ptr<const Mesh>& mesh,
                                       const RenderSettings& settings) const {
  if (!mesh) throw std::invalid_argument("GpuRenderer: missing mesh");
  return render_frame(*mesh, settings, mesh);
}

FrameBuffer GpuRenderer::render_frame(const Mesh& mesh, const RenderSettings& settings,
                                      const std::shared_ptr<const Mesh>& cache_key) const {
  if (settings.width > 16384 || settings.height > 16384) // limit pulled from cpu renderer
    throw std::invalid_argument("GpuRenderer: image sides are limited to 16384 pixels");
  FrameBuffer frame{settings.width, settings.height, {}};
  if (frame.width == 0 || frame.height == 0) return frame;
  if (mesh.normals.size() != mesh.positions.size())
    throw std::invalid_argument("GpuRenderer: each vertex needs a normal");

  const auto color = settings.clear_color;
  if (!std::isfinite(color.x) || !std::isfinite(color.y) || !std::isfinite(color.z))
    throw std::invalid_argument("Clear color must be finite");

  const std::size_t count = std::size_t(frame.width) * frame.height;
  frame.rgba.resize(count);

  std::lock_guard lock(scratch_->mutex);
  int device = 0;
  gpu::check_cuda(cudaGetDevice(&device), "Get current CUDA device");
  auto& buffers = scratch_->devices[device];

  const std::size_t vertex_count = mesh.vertex_count();
  const std::size_t triangle_count = mesh.triangle_count();
  buffers.pixels.resize(count);
  buffers.visibility.resize(count);
  buffers.vertices.resize(vertex_count);
  buffers.world_normals.resize(vertex_count);

  const bool upload_mesh = !cache_key || buffers.uploaded_mesh.lock() != cache_key;
  if (upload_mesh) {
    buffers.uploaded_mesh.reset();
    buffers.positions.resize(vertex_count);
    buffers.normals.resize(vertex_count);
    buffers.colors.resize(mesh.colors.size());
    buffers.triangles.resize(triangle_count);
    buffers.positions.upload(mesh.positions.data());
    buffers.normals.upload(mesh.normals.data());
    buffers.colors.upload(mesh.colors.data());
    buffers.triangles.upload(mesh.triangles.data());
  }

  // prepare the matrices for all the vertices
  auto constants = pipeline::make_frame_constants(
      settings.model, settings.view, settings.projection,
      static_cast<std::int32_t>(frame.width), static_cast<std::int32_t>(frame.height));
  constants.light_direction = math::normalize_or(settings.light_direction, math::vec3(0.0f, 0.0f, 1.0f));
  constants.clear_color = color;
  constants.ambient = settings.ambient;
  constants.diffuse = settings.diffuse;

  gpu::check_cuda(cudaMemset(buffers.visibility.data(), 0xff, count * sizeof(unsigned long long)),
                  "Clear visibility buffer");
  gpu::transform(constants, buffers.positions.data(), buffers.normals.data(), vertex_count,
                 buffers.vertices.data(), buffers.world_normals.data());
  gpu::raster(constants, buffers.vertices.data(), buffers.triangles.data(), triangle_count,
              buffers.visibility.data());
  // Shading writes every output pixel, including the background.
  gpu::shade(constants, buffers.visibility.data(), buffers.triangles.data(), buffers.vertices.data(),
             buffers.world_normals.data(), buffers.colors.data(), buffers.pixels.data());

  buffers.pixels.download(frame.rgba.data());
  if (upload_mesh) buffers.uploaded_mesh = cache_key;
  return frame;
}

} 
