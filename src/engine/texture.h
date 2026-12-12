#pragma once

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vibe {

// One uploaded 2D texture: device-local image + view + the VMA allocation
// that backs it. Sampler is shared across textures and owned elsewhere.
struct Texture2D {
    VkImage       image  = VK_NULL_HANDLE;
    VmaAllocation alloc  = nullptr;
    VkImageView   view   = VK_NULL_HANDLE;
    int           width  = 0;
    int           height = 0;
    bool          ok     = false;
};

// Load + upload an image file (JPG/PNG via stb_image) as a 2D Vulkan
// texture. Returns ok=false if the file is missing or can't be decoded —
// callers using a probe-paths pattern should check `ok` and try the next
// path. The implementation owns its own staging buffer and one-shot upload
// command; it waits queue idle before returning.
//
// `format` controls how the GPU samples the data: pass VK_FORMAT_R8G8B8A8_SRGB
// for albedo (sampler does the gamma decode for free), R8G8B8A8_UNORM for
// data-textures like normal/roughness maps.
// `compress` (default): kept BC7 in video memory through the run-time cache (engine/tex_cache.h)
// when it keeps well - pass false for an image the caller later writes into or blits from.
Texture2D upload_texture_from_file(VkDevice device, VmaAllocator alloc,
                                   VkQueue queue, uint32_t queue_family,
                                   const std::string& path, VkFormat format, bool compress = true);

// Upload an already-decoded, tightly-packed RGBA8 mip-0 buffer (w*h*4
// bytes) as a 2D texture with a GPU-generated mip chain. Same proven
// path as the file loader; used for procedurally-baked textures that
// never touch disk. `label` is for logging only.
Texture2D upload_texture_from_pixels(VkDevice device, VmaAllocator alloc,
                                     VkQueue queue, uint32_t queue_family,
                                     const unsigned char* pixels,
                                     int w, int h, VkFormat format,
                                     const char* label, bool compress = true);
// A picture file under a label of its own: its packed copy next to it (<path>.vtex) is read without decoding
// the file; without one the file is decoded and found in / given to the run-time cache by `label` (texture.cpp).
Texture2D upload_texture_from_file_as(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family,
                                      const std::string& path, VkFormat format, const char* label);
// The same (plain RGBA8, mips made on the GPU), NOT waited for: *done turns true once the GPU has written it
// (mesh.h gpu_async_reap, once a frame) - only then may it be sampled. Main thread. For pictures made while
// playing (the map's layers: their upload drained the GPU twice, 8 - 10 ms of the frame - 2026-12-08).
Texture2D upload_texture_from_pixels_async(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family,
                                           const unsigned char* pixels, int w, int h, VkFormat format,
                                           const char* label, std::shared_ptr<std::atomic<bool>> done);

void destroy_texture_2d(VkDevice device, VmaAllocator alloc, Texture2D& t);

// ---- Streaming / parallel texture loading -----------------------------
// CPU-side decode result. Holds malloc()'d RGBA8 pixel buffer that must
// be freed via free() after the corresponding GPU upload. Width/height
// are zero on failure (file missing or stbi_load failed).
struct TextureCpuPixels {
    unsigned char* pixels = nullptr;   // malloc()'d, RGBA8 w*h*4 bytes
    int            width  = 0;
    int            height = 0;
    std::string    debug_path;         // for logging; copied from request
    // Or (pixels == nullptr) the packed copy (engine/tex_pack.h): BC7 blocks, `packed_mips` mips
    // from width x height down - uploaded as they are.
    std::vector<uint8_t> packed;
    int            packed_mips = 0;
    uint32_t       packed_format = 1;  // texpack::kFormatBC7 or kFormatRGBA8
    std::string    packed_path;        // the file `packed` was read from (texture_stream_source)
    bool loaded() const { return pixels != nullptr || !packed.empty(); }
};

// The file or its packed copy (<path>.vtex, engine/tex_pack.h) is there. The resolvers that
// probe several roots for a texture use it: a release ships only the packed copy.
bool texture_file_exists(const std::string& path);

// Decode-only helper. Tries .qtc cache then stbi_load(). No GPU work —
// safe to call from any thread. Returns empty struct on failure. Caller
// must free `pixels` with std::free() after upload completes.
TextureCpuPixels decode_texture_pixels(const std::string& path);

// Upload an already-decoded buffer (from decode_texture_pixels). This
// MUST be called from the thread that owns the graphics queue (Vulkan
// queues are externally synchronised). Frees the input pixel buffer on
// successful upload OR on failure — the caller need not free it.
// Open / close an upload batch (see texture.cpp): uploads inside a batch
// do not stall on the GPU one by one; flush waits once and frees staging.
void texture_upload_batch_begin();
void texture_upload_batch_flush(VkDevice device, VmaAllocator alloc, VkQueue queue);
// Wait for pending batched uploads (batch stays open) - call before
// destroying a texture that may still be in a pending upload.
void texture_upload_batch_sync(VkDevice device, VmaAllocator alloc, VkQueue queue);

Texture2D upload_decoded_pixels(VkDevice device, VmaAllocator alloc,
                                 VkQueue queue, uint32_t queue_family,
                                 TextureCpuPixels&& pixels, VkFormat format);

// ---- Streamed textures (the rule: engine/tex_stream.h; the engine's part: vk_engine/tex_stream_gpu.cpp) ----
// An image uploaded from a packed file (.vtex) can be made again with more or fewer of its levels.
struct TextureStreamSource {
    std::string path;                           // the packed file its levels are read from
    std::string label;
    uint32_t width = 0, height = 0, mips = 0;   // the whole chain in the file
    uint32_t pformat = 1;                       // texpack::kFormatBC7 / kFormatRGBA8
    VkFormat format = VK_FORMAT_UNDEFINED;      // what the caller samples it as (R8G8B8A8 _SRGB / _UNORM)
    uint32_t top = 0;                           // the level the image starts at (0 = whole)
};
// Textures whose label / path starts with `prefix` are uploaded with only their levels of at most
// `tail_dim` texels a side when their packed copy is there (the rest comes by need).
void texture_stream_opt_in(const std::string& prefix, uint32_t tail_dim);
void texture_stream_opt_clear();
// The packed source of an image uploaded by this file's functions; false: none (plain RGBA8).
bool texture_stream_source(VkImage image, TextureStreamSource& out);
void texture_stream_forget(VkImage image);
struct TextureStreamStaged {
    VkBuffer buf = VK_NULL_HANDLE; VmaAllocation alloc = nullptr; VkDeviceSize bytes = 0; uint32_t top = 0; bool ok = false;
    VkImage image = VK_NULL_HANDLE; VmaAllocation image_alloc = nullptr; VkImageView view = VK_NULL_HANDLE;
};
// Reads the levels from `top` down into a staging buffer and makes the (still empty) image for them.
// Any thread: the file, the allocations and the image are all made off the frame's thread.
TextureStreamStaged texture_stream_read(VkDevice device, VmaAllocator alloc, const TextureStreamSource& s, uint32_t top);
void texture_stream_discard(VkDevice device, VmaAllocator alloc, TextureStreamStaged& st);
// Starts the copy into the image without waiting (mesh.h gpu_async_submit); *done turns true when the
// GPU has written it - only then may it be sampled. Main thread. Takes the staging buffer.
Texture2D texture_stream_upload(VkDevice device, VmaAllocator alloc, VkQueue queue, uint32_t queue_family,
                                const TextureStreamSource& s, TextureStreamStaged st, std::shared_ptr<std::atomic<bool>> done);

// Background decode pool. Lets the engine kick off JPG decodes BEFORE
// the texture init step actually runs — the decodes overlap with the
// expensive terrain mesh upload + BLAS build that sits between them in
// VulkanEngine::init(), so by the time init_textures() walks the
// futures the CPU decode work is already done and only the serial GPU
// uploads remain. Wins ~1-2s of init wall-clock for free.
//
// Caller pattern:
//   auto handle = start_background_decode({{"path/a.jpg", FMT_A}, ...});
//   ... other init work that takes >= 1 sec ...
//   auto pixels = finish_background_decode(handle);   // typically no wait
//   for (auto& p : pixels) upload_decoded_pixels(...);
struct BackgroundDecodeJob;
struct BackgroundDecodeHandle {
    BackgroundDecodeJob* job = nullptr;       // opaque to caller
};
BackgroundDecodeHandle start_background_decode(
    const std::vector<std::string>& paths);
std::vector<TextureCpuPixels> finish_background_decode(BackgroundDecodeHandle h);

} // namespace vibe
