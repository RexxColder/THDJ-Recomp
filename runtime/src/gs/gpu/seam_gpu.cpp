// Seam WebGPU (PS2_SEAMGPU): one validated native batch (the 2F40 geometry of THDJ) drawn by a real WebGPU render pipeline into an
// RGBA8 target, then composed into the emulated graphics memory with the GS's test/blend/depth rules. It is the GPU step after the
// packet-validated seam: the painter's own rasterizer no longer sees this batch. Default off; gif.cpp only calls seam_packet for the
// private kSeamFlag message that vu_micro builds when PS2_SEAMGPU matches.
//
// The batch arrives with the kick-time VU1 constants and the input mesh (the same data native_packet validated against the guest
// packet). The vertex shader reproduces the microprogram transform (proto/seam_native.wgsl); the fragment shader samples the PSMT8 +
// CLUT texture from a read-back of graphics memory with the GS's integer bilinear blend and modulation; the compute step applies
// alpha test, alpha blend, fog and the 24-bit depth test and writes color/depth where the GS stream would have written them.
#include "seam_gpu.hpp"

#include "gpu.hpp"

#include "../gs.hpp"
#include "../gif.hpp"

#include <webgpu/webgpu.h>
#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef __EMSCRIPTEN__
namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);  // gs.cpp (the shader address tables, same order as the GPU copy)
}

namespace ps2::gs::gpu {
namespace {

constexpr std::uint32_t kWidth = 640, kHeight = 448;
constexpr std::uint32_t kHeader = 32;
constexpr std::uint32_t kMagic0 = 0x5345414Du;  // "SEAM"
constexpr std::uint32_t kMagic1 = 0x47505531u;  // "GPU1"
constexpr std::uint64_t kReadbackBytes = 1u << 20;

void *g_device = nullptr, *g_queue = nullptr, *g_vram = nullptr;
WGPUDevice g_dev = nullptr;
WGPUQueue g_q = nullptr;
WGPUBuffer g_mem = nullptr;

WGPUShaderModule g_module = nullptr;
WGPURenderPipeline g_pipeline = nullptr;
WGPUComputePipeline g_compose = nullptr;
WGPUBindGroup g_render_group = nullptr, g_compose_group = nullptr;
WGPUTexture g_color = nullptr, g_cover = nullptr, g_z = nullptr;
WGPUTextureView g_color_view = nullptr, g_cover_view = nullptr, g_z_view = nullptr;
WGPUBuffer g_vertices = nullptr, g_uniform = nullptr, g_decoded = nullptr, g_compose_uniform = nullptr, g_readback = nullptr;
bool g_ready = false, g_broken = false;
std::vector<std::uint32_t> g_tables;
std::uint64_t g_draws = 0;

struct GpuVertex {
    float pos[3];
    float uv[2];
    float color[4];
};
static_assert(sizeof(GpuVertex) == 36, "vertex stride");

WGPUStringView sv(const char *s) {
    WGPUStringView v;
    v.data = s;
    v.length = WGPU_STRLEN;
    return v;
}

const char *kShader = R"(
struct U {
  m0: vec4<f32>,
  m1: vec4<f32>,
  m2: vec4<f32>,
  m3: vec4<f32>,
  params: vec4<f32>,   // proj, xyoffset.x, xyoffset.y, fog factor
  view: vec4<f32>,     // width, height, 0, 0
  misc: vec4<u32>,     // tcc, tfx, fog on, fog.r
  fog: vec4<u32>,      // fog.g, fog.b, 0, 0
  tex: vec4<u32>,      // tw, th, wms, wmt
  minmax: vec4<u32>,   // minu, maxu, minv, maxv
  flags: vec4<u32>,    // mag linear, min linear, fba, 0
};
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> texels: array<u32>;

struct VsIn {
  @location(0) pos: vec3<f32>,
  @location(1) uv: vec2<f32>,
  @location(2) color: vec4<f32>,
};
struct VsOut {
  @builtin(position) clip: vec4<f32>,
  @location(0) uv: vec2<f32>,
  @location(1) @interpolate(linear) color: vec4<f32>,
  @location(2) @interpolate(linear) z: f32,
};

@vertex
fn vs_main(in: VsIn) -> VsOut {
  var out: VsOut;
  let world = u.m3 + u.m0 * in.pos.x + u.m1 * in.pos.y + u.m2 * in.pos.z;
  let q = u.params.x / world.w;
  let v = world * q;
  let fx = i32(v.x * 16.0);
  let fy = i32(v.y * 16.0);
  let sx = f32(bitcast<u32>(fx) & 0xFFFFu) / 16.0;
  let sy = f32(fx >> 16) / 16.0;
  let p = vec2<f32>(sx, sy) - u.params.yz;
  let ndc = vec2<f32>(p.x / u.view.x * 2.0 - 1.0, 1.0 - p.y / u.view.y * 2.0);
  out.clip = vec4<f32>(ndc, 0.0, 1.0);
  out.uv = in.uv;
  out.color = in.color;
  out.z = f32(bitcast<u32>(fy) & 0xFFFFFFu) / 16777215.0;
  return out;
}

fn spread_x(x: u32) -> u32 {
  return (x & 1u) | ((x & 6u) << 1u) | ((x & 8u) << 3u) | ((x & 16u) << 4u) | ((x & 32u) << 5u);
}
fn spread_y(y: u32) -> u32 {
  return ((y & 1u) << 1u) | ((y & 6u) << 3u) | ((y & 8u) << 4u) | ((y & 16u) << 5u);
}
fn wrap_coord(v: i32, size: i32, m: u32, mn: u32, mx: u32) -> i32 {
  switch m {
    case 0u: { return v & (size - 1); }
    case 1u: { return clamp(v, 0, size - 1); }
    case 2u: { return clamp(v, i32(mn), i32(mx)); }
    default: { return i32((u32(v) & mn) | mx); }
  }
}
fn fetch(x: i32, y: i32) -> u32 {
  let xx = wrap_coord(x, i32(u.tex.x), u.tex.z, u.minmax.x, u.minmax.y);
  let yy = wrap_coord(y, i32(u.tex.y), u.tex.w, u.minmax.z, u.minmax.w);
  return texels[yy * 256 + xx];
}
fn blend4(c00: u32, c10: u32, c01: u32, c11: u32, fx: f32, fy: f32) -> u32 {
  let a = vec4<f32>(vec4<u32>(c00 & 0xFFu, (c00 >> 8u) & 0xFFu, (c00 >> 16u) & 0xFFu, c00 >> 24u));
  let b = vec4<f32>(vec4<u32>(c10 & 0xFFu, (c10 >> 8u) & 0xFFu, (c10 >> 16u) & 0xFFu, c10 >> 24u));
  let c = vec4<f32>(vec4<u32>(c01 & 0xFFu, (c01 >> 8u) & 0xFFu, (c01 >> 16u) & 0xFFu, c01 >> 24u));
  let d = vec4<f32>(vec4<u32>(c11 & 0xFFu, (c11 >> 8u) & 0xFFu, (c11 >> 16u) & 0xFFu, c11 >> 24u));
  let top = a + (b - a) * fx;
  let bottom = c + (d - c) * fx;
  let o = clamp(top + (bottom - top) * fy + vec4<f32>(0.5), vec4<f32>(0.0), vec4<f32>(255.0));
  return u32(o.x) | (u32(o.y) << 8u) | (u32(o.z) << 16u) | (u32(o.w) << 24u);
}
fn sample(uv: vec2<f32>) -> u32 {
  let uu = uv.x - 0.5;
  let vv = uv.y - 0.5;
  let x0 = i32(floor(uu));
  let y0 = i32(floor(vv));
  let fx = uu - f32(x0);
  let fy = vv - f32(y0);
  if (u.flags.x == 0u) {
    return fetch(x0, y0);
  }
  return blend4(fetch(x0, y0), fetch(x0 + 1, y0), fetch(x0, y0 + 1), fetch(x0 + 1, y0 + 1), fx, fy);
}

struct FsOut {
  @location(0) color: vec4<f32>,
  @location(1) cover: f32,
  @location(2) z: f32,
};

@fragment
fn fs_main(in: VsOut) -> FsOut {
  var out: FsOut;
  let t = sample(in.uv * vec2<f32>(f32(u.tex.x), f32(u.tex.y)));
  var tr = i32(t & 0xFFu);
  var tg = i32((t >> 8u) & 0xFFu);
  var tb = i32((t >> 16u) & 0xFFu);
  var ta = i32(t >> 24u);
  let vc = in.color;
  let vr = i32(round(vc.r * 255.0));
  let vg = i32(round(vc.g * 255.0));
  let vb = i32(round(vc.b * 255.0));
  let va = i32(round(vc.a * 255.0));
  var r = vr;
  var g = vg;
  var b = vb;
  var a = va;
  let tcc = u.misc.x != 0u;
  switch u.misc.y {
    case 0u: {
      r = clamp((tr * vr) >> 7, 0, 255);
      g = clamp((tg * vg) >> 7, 0, 255);
      b = clamp((tb * vb) >> 7, 0, 255);
      if (tcc) { a = clamp((ta * va) >> 7, 0, 255); }
    }
    case 1u: {
      r = tr; g = tg; b = tb;
      if (tcc) { a = ta; }
    }
    case 2u: {
      r = clamp(((tr * vr) >> 7) + va, 0, 255);
      g = clamp(((tg * vg) >> 7) + va, 0, 255);
      b = clamp(((tb * vb) >> 7) + va, 0, 255);
      if (tcc) { a = clamp(ta + va, 0, 255); }
    }
    default: {
      r = clamp(((tr * vr) >> 7) + va, 0, 255);
      g = clamp(((tg * vg) >> 7) + va, 0, 255);
      b = clamp(((tb * vb) >> 7) + va, 0, 255);
      if (tcc) { a = ta; }
    }
  }
  if (u.misc.z != 0u) {
    let f = i32(u.params.w);
    let fr = i32(u.misc.w);
    let fg = i32(u.fog.x);
    let fb = i32(u.fog.y);
    r = (f * r + (255 - f) * fr) >> 8u;
    g = (f * g + (255 - f) * fg) >> 8u;
    b = (f * b + (255 - f) * fb) >> 8u;
  }
  out.color = vec4<f32>(f32(r) / 255.0, f32(g) / 255.0, f32(b) / 255.0, f32(a) / 255.0);
  out.cover = 1.0;
  out.z = in.z;
  return out;
}

// ---- composition into the emulated graphics memory ----
struct C {
  frame: vec4<u32>,    // fbp, fbw, zbp, zpsm
  scissor: vec4<u32>,  // x0, y0, x1, y1 (inclusive)
  test: vec4<u32>,     // ate, atst, aref, afail
  alpha: vec4<u32>,    // abe, a, b, fix
  alpha2: vec4<u32>,   // c, d, pabe, fba
  misc: vec4<u32>,     // colclamp, zte, ztst, zmsk
  size: vec4<u32>,     // width, height, 0, 0
  pad: vec4<u32>,
};
@group(0) @binding(0) var<storage, read_write> vram: array<u32>;
@group(0) @binding(1) var color_tex: texture_2d<f32>;
@group(0) @binding(2) var cover_tex: texture_2d<f32>;
@group(0) @binding(3) var z_tex: texture_2d<f32>;
@group(0) @binding(4) var<uniform> c: C;

const kBlockZ = array<u32, 32>(
  24u, 25u, 28u, 29u, 8u, 9u, 12u, 13u,
  26u, 27u, 30u, 31u, 10u, 11u, 14u, 15u,
  16u, 17u, 20u, 21u, 0u, 1u, 4u, 5u,
  18u, 19u, 22u, 23u, 2u, 3u, 6u, 7u);
const kColumn = array<u32, 16>(0u, 1u, 4u, 5u, 8u, 9u, 12u, 13u, 2u, 3u, 6u, 7u, 10u, 11u, 14u, 15u);

fn frame_word(fbp: u32, fbw: u32, x: u32, y: u32) -> u32 {
  let page = fbp * 256u + ((x >> 6u) + (y >> 5u) * fbw) * 8192u;
  return (page >> 2u) + spread_x(x & 63u) + spread_y(y & 31u);
}
fn z_word(zbp: u32, zbw: u32, x: u32, y: u32) -> u32 {
  let page = zbp * 256u + ((x >> 6u) + (y >> 5u) * zbw) * 8192u;
  let n = kBlockZ[((y >> 3u) & 3u) * 8u + ((x >> 3u) & 7u)] * 64u + ((y & 7u) >> 1u) * 16u + kColumn[(y & 1u) * 8u + (x & 7u)];
  return (page >> 2u) + n;
}

@compute @workgroup_size(8, 8)
fn compose(@builtin(global_invocation_id) id: vec3<u32>) {
  let x = id.x;
  let y = id.y;
  if (x >= c.size.x || y >= c.size.y) { return; }
  if (x < c.scissor.x || x > c.scissor.z || y < c.scissor.y || y > c.scissor.w) { return; }
  let cov = textureLoad(cover_tex, vec2<i32>(i32(x), i32(y)), 0).r;
  if (cov < 0.5) { return; }
  let col = textureLoad(color_tex, vec2<i32>(i32(x), i32(y)), 0);
  let z = u32(round(textureLoad(z_tex, vec2<i32>(i32(x), i32(y)), 0).r * 16777215.0)) & 0xFFFFFFu;
  let fw = frame_word(c.frame.x, c.frame.y, x, y);
  let old = vram[fw];
  let dr = i32(old & 0xFFu);
  let dg = i32((old >> 8u) & 0xFFu);
  let db = i32((old >> 16u) & 0xFFu);
  let da = i32(old >> 24u);
  var sr = i32(round(col.r * 255.0));
  var sg = i32(round(col.g * 255.0));
  var sb = i32(round(col.b * 255.0));
  var sa = i32(round(col.a * 255.0));
  var write_fb = true;
  var write_z = (c.misc.w == 0u);
  var write_alpha = true;
  if (c.test.x != 0u) {
    var ok = false;
    switch c.test.y {
      case 0u: { ok = false; }
      case 1u: { ok = true; }
      case 2u: { ok = sa < i32(c.test.z); }
      case 3u: { ok = sa <= i32(c.test.z); }
      case 4u: { ok = sa == i32(c.test.z); }
      case 5u: { ok = sa >= i32(c.test.z); }
      case 6u: { ok = sa > i32(c.test.z); }
      default: { ok = sa != i32(c.test.z); }
    }
    if (!ok) {
      switch c.test.w {
        case 0u: { return; }
        case 1u: { write_z = false; }
        case 2u: { write_fb = false; }
        default: { write_z = false; write_alpha = false; }
      }
    }
  }
  if (write_fb) {
    var r = sr;
    var g = sg;
    var b = sb;
    if (c.alpha.x != 0u && (c.alpha2.z == 0u || (sa & 0x80) != 0)) {
      let ba = i32(c.alpha.y);
      let bb = i32(c.alpha.z);
      let bc = i32(c.alpha2.x);
      let bd = i32(c.alpha2.y);
      var cc = i32(c.alpha.w);
      if (bc == 0) { cc = sa; } else if (bc == 1) { cc = da; }
      var av = 0;
      var bv = 0;
      var dv = 0;
      if (ba == 0) { av = sr; } else if (ba == 1) { av = dr; }
      if (bb == 0) { bv = sr; } else if (bb == 1) { bv = dr; }
      if (bd == 0) { dv = sr; } else if (bd == 1) { dv = dr; }
      r = (((av - bv) * cc) >> 7u) + dv;
      if (ba == 0) { av = sg; } else if (ba == 1) { av = dg; }
      if (bb == 0) { bv = sg; } else if (bb == 1) { bv = dg; }
      if (bd == 0) { dv = sg; } else if (bd == 1) { dv = dg; }
      g = (((av - bv) * cc) >> 7u) + dv;
      if (ba == 0) { av = sb; } else if (ba == 1) { av = db; }
      if (bb == 0) { bv = sb; } else if (bb == 1) { bv = db; }
      if (bd == 0) { dv = sb; } else if (bd == 1) { dv = db; }
      b = (((av - bv) * cc) >> 7u) + dv;
      if (c.misc.x != 0u) {
        r = clamp(r, 0, 255); g = clamp(g, 0, 255); b = clamp(b, 0, 255);
      } else {
        r = r & 0xFF; g = g & 0xFF; b = b & 0xFF;
      }
    } else if (c.misc.x == 0u) {
      r = r & 0xFF; g = g & 0xFF; b = b & 0xFF;
    }
    var oa = sa & 0xFF;
    if (c.alpha2.w != 0u) { oa = oa | 0x80; }
    if (!write_alpha) { oa = da; }
    vram[fw] = (u32(r) & 0xFFu) | ((u32(g) & 0xFFu) << 8u) | ((u32(b) & 0xFFu) << 16u) | (u32(oa) << 24u);
  }
  if (write_z && c.misc.y != 0u) {
    let zw = z_word(c.frame.z, c.frame.y, x, y);
    let oldz = vram[zw] & 0xFFFFFFu;
    var zpass = true;
    switch c.misc.z {
      case 0u: { zpass = false; }
      case 1u: { zpass = true; }
      case 2u: { zpass = z >= oldz; }
      default: { zpass = z > oldz; }
    }
    if (zpass) { vram[zw] = (vram[zw] & 0xFF000000u) | z; }
  }
}
)";

bool ensure() {
    if (g_ready) return true;
    if (g_broken) return false;
    if (!g_device || !g_queue || !g_vram) return false;
    g_dev = static_cast<WGPUDevice>(g_device);
    g_q = static_cast<WGPUQueue>(g_queue);
    g_mem = static_cast<WGPUBuffer>(g_vram);
    ps2::gs::swizzle_tables(g_tables);
    if (g_tables.size() < 20480u + 64u * 128u) return false;

    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = sv(kShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &src.chain;
    g_module = wgpuDeviceCreateShaderModule(g_dev, &md);
    if (!g_module) {
        std::fprintf(stderr, "[seam-gpu] shader module failed; the packet falls back to the guest path\n");
        g_broken = true;
        return false;
    }

    WGPUVertexAttribute attrs[3] = {WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT};
    attrs[0].format = WGPUVertexFormat_Float32x3;
    attrs[0].offset = 0;
    attrs[0].shaderLocation = 0;
    attrs[1].format = WGPUVertexFormat_Float32x2;
    attrs[1].offset = 12;
    attrs[1].shaderLocation = 1;
    attrs[2].format = WGPUVertexFormat_Float32x4;
    attrs[2].offset = 20;
    attrs[2].shaderLocation = 2;
    WGPUVertexBufferLayout vbl = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.arrayStride = sizeof(GpuVertex);
    vbl.attributeCount = 3;
    vbl.attributes = attrs;

    WGPUColorTargetState targets[3] = {WGPU_COLOR_TARGET_STATE_INIT, WGPU_COLOR_TARGET_STATE_INIT, WGPU_COLOR_TARGET_STATE_INIT};
    targets[0].format = WGPUTextureFormat_RGBA8Unorm;
    targets[0].writeMask = WGPUColorWriteMask_All;
    targets[1].format = WGPUTextureFormat_R8Unorm;
    targets[1].writeMask = WGPUColorWriteMask_Red;
    targets[2].format = WGPUTextureFormat_R32Float;
    targets[2].writeMask = WGPUColorWriteMask_Red;
    WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
    fs.module = g_module;
    fs.entryPoint = sv("fs_main");
    fs.targetCount = 3;
    fs.targets = targets;
    WGPURenderPipelineDescriptor pd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.vertex.module = g_module;
    pd.vertex.entryPoint = sv("vs_main");
    pd.vertex.bufferCount = 1;
    pd.vertex.buffers = &vbl;
    pd.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    pd.primitive.cullMode = WGPUCullMode_None;
    pd.primitive.frontFace = WGPUFrontFace_CCW;
    pd.multisample.count = 1;
    pd.multisample.mask = 0xFFFFFFFFu;
    pd.fragment = &fs;
    g_pipeline = wgpuDeviceCreateRenderPipeline(g_dev, &pd);
    if (!g_pipeline) {
        std::fprintf(stderr, "[seam-gpu] render pipeline failed; the packet falls back to the guest path\n");
        g_broken = true;
        return false;
    }

    WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cd.compute.module = g_module;
    cd.compute.entryPoint = sv("compose");
    g_compose = wgpuDeviceCreateComputePipeline(g_dev, &cd);
    if (!g_compose) {
        std::fprintf(stderr, "[seam-gpu] compose pipeline failed; the packet falls back to the guest path\n");
        g_broken = true;
        return false;
    }

    WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {kWidth, kHeight, 1};
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    td.format = WGPUTextureFormat_RGBA8Unorm;
    g_color = wgpuDeviceCreateTexture(g_dev, &td);
    td.format = WGPUTextureFormat_R8Unorm;
    g_cover = wgpuDeviceCreateTexture(g_dev, &td);
    td.format = WGPUTextureFormat_R32Float;
    g_z = wgpuDeviceCreateTexture(g_dev, &td);
    if (!g_color || !g_cover || !g_z) {
        g_broken = true;
        return false;
    }
    g_color_view = wgpuTextureCreateView(g_color, nullptr);
    g_cover_view = wgpuTextureCreateView(g_cover, nullptr);
    g_z_view = wgpuTextureCreateView(g_z, nullptr);

    WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size = 64 * sizeof(GpuVertex);
    bd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
    g_vertices = wgpuDeviceCreateBuffer(g_dev, &bd);
    bd.size = 176;
    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    g_uniform = wgpuDeviceCreateBuffer(g_dev, &bd);
    bd.size = 256 * 256 * 4;
    bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
    g_decoded = wgpuDeviceCreateBuffer(g_dev, &bd);
    bd.size = 128;
    bd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    g_compose_uniform = wgpuDeviceCreateBuffer(g_dev, &bd);
    bd.size = kReadbackBytes;
    bd.usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst;
    g_readback = wgpuDeviceCreateBuffer(g_dev, &bd);
    if (!g_vertices || !g_uniform || !g_decoded || !g_compose_uniform || !g_readback) {
        g_broken = true;
        return false;
    }

    WGPUBindGroupLayout render_layout = wgpuRenderPipelineGetBindGroupLayout(g_pipeline, 0);
    WGPUBindGroupEntry re[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    re[0].binding = 0;
    re[0].buffer = g_uniform;
    re[0].size = 176;
    re[1].binding = 1;
    re[1].buffer = g_decoded;
    re[1].size = WGPU_WHOLE_SIZE;
    WGPUBindGroupDescriptor rgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    rgd.layout = render_layout;
    rgd.entryCount = 2;
    rgd.entries = re;
    g_render_group = wgpuDeviceCreateBindGroup(g_dev, &rgd);

    WGPUBindGroupLayout compose_layout = wgpuComputePipelineGetBindGroupLayout(g_compose, 0);
    WGPUBindGroupEntry ce[5] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
                                WGPU_BIND_GROUP_ENTRY_INIT};
    ce[0].binding = 0;
    ce[0].buffer = g_mem;
    ce[0].size = WGPU_WHOLE_SIZE;
    ce[1].binding = 1;
    ce[1].textureView = g_color_view;
    ce[2].binding = 2;
    ce[2].textureView = g_cover_view;
    ce[3].binding = 3;
    ce[3].textureView = g_z_view;
    ce[4].binding = 4;
    ce[4].buffer = g_compose_uniform;
    ce[4].size = 128;
    WGPUBindGroupDescriptor cgd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    cgd.layout = compose_layout;
    cgd.entryCount = 5;
    cgd.entries = ce;
    g_compose_group = wgpuDeviceCreateBindGroup(g_dev, &cgd);
    if (!g_render_group || !g_compose_group) {
        g_broken = true;
        return false;
    }
    g_ready = true;
    std::fprintf(stderr, "[seam-gpu] native render pipeline ready (RGBA8 %ux%u, PSMT4/8+CLUT, compose into VRAM)\n", kWidth, kHeight);
    return true;
}

// Read a range of graphics memory back to the processor. One batch at a time, after the commands before it were drained.
struct MapState {
    bool done = false;
    WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Error;
};
void map_callback(WGPUMapAsyncStatus status, WGPUStringView, void *u1, void *) {
    MapState *st = static_cast<MapState *>(u1);
    st->status = status;
    st->done = true;
}
bool read_vram(std::uint32_t offset, std::uint32_t bytes, std::vector<std::uint8_t> &out) {
    if (!bytes || bytes > kReadbackBytes || offset + bytes > (4u << 20)) return false;
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_dev, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_mem, offset, g_readback, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_q, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    MapState st;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = map_callback;
    cb.userdata1 = &st;
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    while (!st.done) wgpuDevicePoll(g_dev, true, nullptr);
    if (st.status != WGPUMapAsyncStatus_Success) return false;
    const void *p = wgpuBufferGetConstMappedRange(g_readback, 0, bytes);
    if (!p) {
        wgpuBufferUnmap(g_readback);
        return false;
    }
    out.assign(static_cast<const std::uint8_t *>(p), static_cast<const std::uint8_t *>(p) + bytes);
    wgpuBufferUnmap(g_readback);
    return true;
}

std::uint32_t page_addr(std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t pw, std::uint32_t ph) {
    const std::uint32_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    return bp * 256 + ((x / pw) + (y / ph) * per_row) * 8192;
}

bool decode_texture(std::uint32_t tbp, std::uint32_t tbw, std::uint32_t tpsm, std::uint32_t tw, std::uint32_t th, std::uint32_t cbp,
                    std::uint32_t cpsm, std::uint32_t ta0, std::uint32_t ta1, std::vector<std::uint32_t> &out) {
    if (!tw || !th || tw > 256 || th > 256 || cpsm > 2 || (tpsm != 0x13u && tpsm != 0x14u)) return false;
    const std::uint32_t pw = 128u, ph = tpsm == 0x14u ? 128u : 64u;
    const std::uint32_t tex_lo = page_addr(tbp, tbw, 0, 0, pw, ph);
    const std::uint32_t tex_hi = page_addr(tbp, tbw, tw - 1, th - 1, pw, ph) + 8192;
    if (tex_lo >= tex_hi || tex_hi > (4u << 20)) return false;
    const std::uint32_t tex_bytes = tex_hi - tex_lo;
    const std::uint32_t pal_lo = page_addr(cbp, 1, 0, 0, 64, 32);
    if (pal_lo + 8192 > (4u << 20)) return false;
    std::vector<std::uint8_t> tex, pal;
    if (!read_vram(tex_lo, tex_bytes, tex)) return false;
    if (!read_vram(pal_lo, 8192, pal)) return false;
    std::uint32_t pal_words[256] = {};
    const std::uint32_t entries = tpsm == 0x14u ? 16u : 256u;
    for (std::uint32_t i = 0; i < entries; ++i) {
        std::uint32_t x, y;
        if (tpsm == 0x14u) {
            x = i & 7u;
            y = i >> 3;
        } else {
            const std::uint32_t j = (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1);
            x = j & 15u;
            y = j >> 4;
        }
        if (cpsm == 2u) {
            // PSMCT16 palette: the GS expands 5-bit channels and takes alpha from TEXA (0x80 when bit 15 is set).
            const std::uint32_t off = g_tables[4096u + (y & 63u) * 64u + (x & 63u)];
            if (off + 2u > pal.size()) return false;
            std::uint16_t c16;
            std::memcpy(&c16, pal.data() + off, 2);
            const std::uint32_t r = (c16 & 0x1Fu) << 3u, g = ((c16 >> 5u) & 0x1Fu) << 3u, b = ((c16 >> 10u) & 0x1Fu) << 3u;
            const std::uint32_t a = (c16 & 0x8000u) ? ta1 : ta0;
            pal_words[i] = r | (g << 8u) | (b << 16u) | (a << 24u);
        } else {
            // PSMCT32 / PSMCT24 palette: g_off32 is already a byte offset into the page.
            const std::uint32_t off = g_tables[(y & 31u) * 64u + (x & 63u)];
            if (off + 4u > pal.size()) return false;
            std::uint32_t c;
            std::memcpy(&c, pal.data() + off, 4);
            pal_words[i] = cpsm == 1u ? (c & 0xFFFFFFu) : c;
        }
    }
    const std::uint32_t per_row = std::max<std::uint32_t>(1, tbw * 64 / 128);
    out.assign(256 * 256, 0);
    for (std::uint32_t y = 0; y < th; ++y) {
        for (std::uint32_t x = 0; x < tw; ++x) {
            std::uint32_t idx;
            if (tpsm == 0x14u) {
                const std::uint32_t n = g_tables[28672u + (y & 127u) * 128u + (x & 127u)];
                const std::uint32_t addr = (x / 128u + (y / 128u) * per_row) * 8192u + n / 2u;
                if (addr >= tex.size()) return false;
                idx = (n & 1u) ? (tex[addr] >> 4) : (tex[addr] & 15u);
            } else {
                const std::uint32_t n = g_tables[20480u + (y & 63u) * 128u + (x & 127u)];
                const std::uint32_t addr = (x / 128u + (y / 64u) * per_row) * 8192u + n;
                if (addr >= tex.size()) return false;
                idx = tex[addr];
            }
            out[y * 256 + x] = pal_words[idx & 255u];
        }
    }
    return true;
}

bool supported(const State &s, std::uint32_t &why) {
    const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint32_t prim = static_cast<std::uint32_t>(s.prim) & 7u;
    if (prim != 4u) { why = 1; return false; }
    if (((attr >> 8) & 1u) != 0u) { why = 2; return false; }       // FST
    if (((attr >> 3) & 1u) == 0u) { why = 3; return false; }       // IIP
    if (((attr >> 4) & 1u) == 0u) { why = 4; return false; }       // TME
    if (((attr >> 6) & 1u) == 0u) { why = 5; return false; }       // ABE (the validated batch is blended)
    const std::uint64_t tex0 = c.tex0;
    const std::uint32_t tpsm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu, cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu,
                      csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    if ((tpsm != 0x13u && tpsm != 0x14u) || cpsm > 2u || csm != 0u || ((tex0 >> 56) & 0x1Fu) != 0u) { why = 6; return false; }
    if (((tex0 >> 26) & 0xFu) > 8u || ((tex0 >> 30) & 0xFu) > 8u) { why = 7; return false; }
    if (((tex0 >> 35) & 3u) != 0u) { why = 8; return false; }       // TFX
    const std::uint32_t tex1 = static_cast<std::uint32_t>(c.tex1);
    if ((tex1 & 1u) != 0u) { why = 9; return false; }  // LCM (level 0 only; MXL is accepted when the batch magnifies)
    const std::uint32_t clamp = static_cast<std::uint32_t>(c.clamp);
    const std::uint32_t wms = clamp & 3u, wmt = (clamp >> 2) & 3u;
    if (wms > 1u || wmt > 1u) { why = 10; return false; }
    const std::uint64_t frame = c.frame;
    const std::uint32_t fpsm = static_cast<std::uint32_t>(frame >> 24) & 0x3Fu;
    if (fpsm != 0u || (frame >> 32) != 0u) { why = 11; return false; }
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    if (zpsm != 0x31u) { why = 12; return false; }
    const std::uint32_t test = static_cast<std::uint32_t>(c.test);
    if ((test >> 14) & 1u) { why = 13; return false; }  // DATE
    const std::uint32_t alpha = static_cast<std::uint32_t>(c.alpha);
    const std::uint32_t a = alpha & 3u, b = (alpha >> 2) & 3u, cc = (alpha >> 4) & 3u, d = (alpha >> 6) & 3u;
    if (a > 2u || b > 2u || cc > 2u || d > 2u) { why = 14; return false; }
    if (s.dthe & 1u) { why = 15; return false; }
    return true;
}

const char *why_text(std::uint32_t why) {
    switch (why) {
    case 1: return "primitive is not a triangle strip";
    case 2: return "fixed texture coordinates";
    case 3: return "flat colours";
    case 4: return "untextured";
    case 5: return "not blended";
    case 6: return "texture is not PSMT4/PSMT8+CLUT32";
    case 7: return "texture larger than 256";
    case 8: return "texture function is not modulate";
    case 9: return "LOD clamp (LCM)";
    case 10: return "texture wrap other than repeat";
    case 11: return "frame format other than PSMCT32";
    case 12: return "depth format other than PSMZ24";
    case 13: return "destination alpha test";
    case 14: return "blend factors outside the pipeline";
    case 15: return "dithering";
    default: return "unsupported state";
    }
}

}  // namespace

int seam_packet(const std::uint8_t *data, std::uint32_t qwc) {
    if (!data || qwc < kHeader) return 0;
    if (!g_device) {
        g_device = gpu::seam_device();
        g_queue = gpu::seam_queue();
        g_vram = gpu::seam_vram();
    }
    const std::uint32_t *w = reinterpret_cast<const std::uint32_t *>(data);
    if (w[0] != kMagic0 || w[1] != kMagic1) return 0;
    const std::uint32_t hq = w[2], fq = w[3], count = w[4];
    const std::uint32_t mesh_q = count * 2u;
    if (hq != kHeader / 4u || count == 0 || count > 64 || qwc != hq + mesh_q + fq) {
        std::fprintf(stderr, "[seam-gpu] malformed native packet (%u qwords, count %u, fallback %u)\n", qwc, count, fq);
        return 1;
    }
    const std::uint8_t *fallback = data + static_cast<std::size_t>(hq + mesh_q) * 16;
    // The whole native packet walks the GS state machine (prefix, geometry tag, path alignment) with the painter's draws suppressed;
    // the state of the last captured draw is what the WebGPU pipeline uses. On any unsupported state the packet is replayed with the
    // painter, exactly as the validated native path did.
    gs::seam_gpu_capture_begin();
    ps2::gif::render(1, fallback, fq);
    State s;
    if (!gs::seam_gpu_capture_end(s)) {
        static bool said = false;
        if (!said) { said = true; std::fprintf(stderr, "[seam-gpu] the native packet drew nothing; nothing to replace\n"); }
        return 1;
    }
    std::uint32_t why = 0;
    if (!supported(s, why)) {
        static std::uint32_t shown = 0;
        if (shown < 24) {
            ++shown;
            std::fprintf(stderr, "[seam-gpu] state not covered (%s); packet falls back to the validated GIF path\n", why_text(why));
        }
        ps2::gif::render(1, fallback, fq);
        return 1;
    }
    if (g_broken) {
        ps2::gif::render(1, fallback, fq);
        return 1;
    }
    if (!gpu::scale() || gpu::scale() != 1) {
        static bool said = false;
        if (!said) { said = true; std::fprintf(stderr, "[seam-gpu] internal scale is not 1; packet falls back\n"); }
        ps2::gif::render(1, fallback, fq);
        return 1;
    }
    if (!ensure()) {
        ps2::gif::render(1, fallback, fq);
        return 1;
    }

    const std::uint64_t attr = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
    const Context &c = s.ctx[(attr >> 9) & 1u];
    const std::uint64_t frame = c.frame, zbuf = c.zbuf;
    const std::uint32_t fbw = static_cast<std::uint32_t>(frame >> 16) & 0x3Fu, fbp = static_cast<std::uint32_t>(frame) & 0x3FFFu;
    const std::uint32_t zbp = static_cast<std::uint32_t>(zbuf) & 0x3FFFu;
    const std::uint64_t scissor = c.scissor;
    std::uint32_t sx0 = static_cast<std::uint32_t>(scissor) & 0x7FFu, sx1 = static_cast<std::uint32_t>(scissor >> 16) & 0x7FFu,
                 sy0 = static_cast<std::uint32_t>(scissor >> 32) & 0x7FFu, sy1 = static_cast<std::uint32_t>(scissor >> 48) & 0x7FFu;
    sx0 = std::min(sx0, kWidth - 1); sx1 = std::min(sx1, kWidth - 1);
    sy0 = std::min(sy0, kHeight - 1); sy1 = std::min(sy1, kHeight - 1);
    if (sx0 > sx1 || sy0 > sy1) {
        ps2::gif::render(1, fallback, fq);
        return 1;
    }
    const std::uint64_t tex0 = c.tex0;
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(tex0 >> 14) & 0x3Fu,
                      tpsm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu, cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t tw = 1u << (static_cast<std::uint32_t>(tex0 >> 26) & 0xFu), th = 1u << (static_cast<std::uint32_t>(tex0 >> 30) & 0xFu);
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    // The state kick may have queued a CLUT load (and an image upload may still be pending): drain it before reading the palette and
    // texture back, so the read-back sees the same bytes the painter would.
    gpu::seam_wait();
    std::vector<std::uint32_t> decoded;
    const std::uint32_t ta0 = static_cast<std::uint32_t>(s.texa) & 0xFFu, ta1 = static_cast<std::uint32_t>(s.texa >> 32) & 0xFFu;
    if (!decode_texture(tbp, tbw, tpsm, tw, th, cbp, cpsm, ta0, ta1, decoded)) {
        static bool said = false;
        if (!said) { said = true; std::fprintf(stderr, "[seam-gpu] texture read-back failed; packet falls back\n"); }
        ps2::gif::render(1, fallback, fq);
        return 1;
    }

    GpuVertex verts[64];
    for (std::uint32_t v = 0; v < count; ++v) {
        const std::uint32_t *m = &w[kHeader + v * 8];
        float pos[3], uv[2];
        std::memcpy(pos, m, 12);
        std::memcpy(uv, m + 3, 8);
        std::memcpy(verts[v].pos, pos, sizeof pos);
        std::memcpy(verts[v].uv, uv, sizeof uv);
        const std::uint32_t rgba = m[5];
        verts[v].color[0] = static_cast<float>(rgba & 0xFFu) / 255.0f;
        verts[v].color[1] = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
        verts[v].color[2] = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
        verts[v].color[3] = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    }

    float u[44] = {};
    std::memcpy(&u[0], &w[8], 64);  // m0..m3
    u[16] = *reinterpret_cast<const float *>(&w[24]);
    const std::uint32_t xy = static_cast<std::uint32_t>(c.xyoffset);
    u[17] = static_cast<float>(xy & 0xFFFFu) / 16.0f;
    u[18] = static_cast<float>((xy >> 32) & 0xFFFFu) / 16.0f;
    u[19] = static_cast<float>((s.fog >> 56) & 0xFFu);
    u[20] = static_cast<float>(kWidth);
    u[21] = static_cast<float>(kHeight);
    u[22] = 0.0f;
    u[23] = 0.0f;
    const std::uint32_t tex1 = static_cast<std::uint32_t>(c.tex1), clamp = static_cast<std::uint32_t>(c.clamp);
    const std::uint32_t alpha = static_cast<std::uint32_t>(c.alpha), test = static_cast<std::uint32_t>(c.test);
    std::uint32_t *ui = reinterpret_cast<std::uint32_t *>(u);
    ui[24] = static_cast<std::uint32_t>(tex0 >> 34) & 1u;  // tcc
    ui[25] = static_cast<std::uint32_t>(tex0 >> 35) & 3u;  // tfx
    ui[26] = ((attr >> 5) & 1u);                      // fog on
    ui[27] = static_cast<std::uint32_t>(s.fogcol) & 0xFFu;
    ui[28] = (static_cast<std::uint32_t>(s.fogcol) >> 8) & 0xFFu;
    ui[29] = (static_cast<std::uint32_t>(s.fogcol) >> 16) & 0xFFu;
    ui[32] = tw;
    ui[33] = th;
    ui[34] = clamp & 3u;                              // wms
    ui[35] = (clamp >> 2) & 3u;                       // wmt
    ui[36] = (clamp >> 4) & 0x3FFu;
    ui[37] = (clamp >> 14) & 0x3FFu;
    ui[38] = (clamp >> 24) & 0x3FFu;
    ui[39] = (clamp >> 34) & 0x3FFu;
    ui[40] = (tex1 >> 5) & 1u;                        // mmag linear
    ui[41] = ((tex1 >> 6) & 7u) == 1u || ((tex1 >> 6) & 7u) >= 4u ? 1u : 0u;  // mmin linear
    ui[42] = c.fba & 1u;
    ui[43] = 0;

    const std::uint32_t alpha_a = alpha & 3u, alpha_b = (alpha >> 2) & 3u, alpha_c = (alpha >> 4) & 3u, alpha_d = (alpha >> 6) & 3u;
    std::uint32_t cu[32] = {};
    cu[0] = fbp; cu[1] = fbw; cu[2] = zbp; cu[3] = 0x31u;
    cu[4] = sx0; cu[5] = sy0; cu[6] = sx1; cu[7] = sy1;
    cu[8] = test & 1u; cu[9] = (test >> 1) & 7u; cu[10] = (test >> 4) & 0xFFu; cu[11] = (test >> 12) & 3u;
    cu[12] = (attr >> 6) & 1u; cu[13] = alpha_a; cu[14] = alpha_b; cu[15] = (alpha >> 8) & 0xFFu;
    cu[16] = alpha_c; cu[17] = alpha_d; cu[18] = s.pabe & 1u; cu[19] = c.fba & 1u;
    cu[20] = s.colclamp & 1u; cu[21] = (test >> 16) & 1u; cu[22] = (test >> 17) & 3u; cu[23] = (zbuf >> 32) & 1u;
    cu[24] = kWidth; cu[25] = kHeight;

    wgpuQueueWriteBuffer(g_q, g_vertices, 0, verts, count * sizeof(GpuVertex));
    wgpuQueueWriteBuffer(g_q, g_uniform, 0, u, sizeof u);
    wgpuQueueWriteBuffer(g_q, g_decoded, 0, decoded.data(), static_cast<std::uint64_t>(decoded.size()) * 4);
    wgpuQueueWriteBuffer(g_q, g_compose_uniform, 0, cu, sizeof cu);

    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_dev, nullptr);
    {
        WGPURenderPassColorAttachment att[3] = {WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT, WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        att[0].view = g_color_view;
        att[0].loadOp = WGPULoadOp_Clear;
        att[0].storeOp = WGPUStoreOp_Store;
        att[0].clearValue = WGPUColor{0.0, 0.0, 0.0, 0.0};
        att[1].view = g_cover_view;
        att[1].loadOp = WGPULoadOp_Clear;
        att[1].storeOp = WGPUStoreOp_Store;
        att[1].clearValue = WGPUColor{0.0, 0.0, 0.0, 0.0};
        att[2].view = g_z_view;
        att[2].loadOp = WGPULoadOp_Clear;
        att[2].storeOp = WGPUStoreOp_Store;
        att[2].clearValue = WGPUColor{0.0, 0.0, 0.0, 0.0};
        WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount = 3;
        rd.colorAttachments = att;
        WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        wgpuRenderPassEncoderSetViewport(rp, 0.0f, 0.0f, static_cast<float>(kWidth), static_cast<float>(kHeight), 0.0f, 1.0f);
        wgpuRenderPassEncoderSetScissorRect(rp, sx0, sy0, sx1 - sx0 + 1, sy1 - sy0 + 1);
        wgpuRenderPassEncoderSetPipeline(rp, g_pipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_render_group, 0, nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(rp, 0, g_vertices, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderDraw(rp, count, 1, 0, 0);
        wgpuRenderPassEncoderEnd(rp);
        wgpuRenderPassEncoderRelease(rp);
    }
    {
        WGPUComputePassDescriptor cp = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cp);
        wgpuComputePassEncoderSetPipeline(pass, g_compose);
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_compose_group, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, (kWidth + 7) / 8, (kHeight + 7) / 8, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_q, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (g_draws++ < 16)
        std::fprintf(stderr, "[seam-gpu] native draw %u vertices, frame %llu, scissor %u,%u-%u,%u, blend %u/%u/%u/%u\n", count,
                     static_cast<unsigned long long>(ps2::frame_count()), sx0, sy0, sx1, sy1, alpha_a, alpha_b, alpha_c, alpha_d);
    return 1;
}

}  // namespace ps2::gs::gpu

#else  // __EMSCRIPTEN__: the seam WebGPU path has no browser implementation; the packet is not built there.
namespace ps2::gs::gpu {
int seam_packet(const std::uint8_t *, std::uint32_t) { return 0; }
}
#endif
