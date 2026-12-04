// GPU particles (vk_engine/gpu_particles_gpu.cpp; engine/gpu_particles.h the CPU's emitters): the
// layouts shared by gpu_particles.comp (emit, simulate, sort) and gpu_particles.vert / .frag (draw).
// Keep in step with state/gpu_particles.h (GpuParams, the buffer sizes) and engine/gpu_particles.h
// (GpuRequest). The particle set is set 0 in the compute pipeline and set 1 in the draw pipeline
// (where set 0 is the scene's): GPUP_SET says which.
#ifndef GPU_PARTICLES_GLSL
#define GPU_PARTICLES_GLSL
#ifndef GPUP_SET
#define GPUP_SET 0
#endif

// One particle, 64 bytes.
//   pos_size: world position, radius (m)
//   vel_age : velocity (m/s), age (s)
//   info    : x life (s), y kind + 16 x flags (flag 1: resting on what it hit), z seed 0..1, w the
//             ground under its emitter (world y; a floor where no better ground is known)
//   color   : rgb albedo (or the glow's colour for sparks and flames), a opacity / strength
struct Particle { vec4 pos_size; vec4 vel_age; vec4 info; vec4 color; };

// One emission request (a burst of `count` particles), 112 bytes: engine/gpu_particles.h GpuRequest.
//   pos.xyz + jit.xyz: a box (half extents) round the point; vel.xyz + vel.w: a ball of that radius
//   (m/s) round the velocity; jit.w radius; color; life = (life, life jitter 0..1, ground y, heat);
//   meta = (first particle of this request in the frame's numbering, count, kind, seed);
//   extra = (radius jitter 0..1, cone: >0 = velocity spread as a cone of this cos round vel, -, -)
struct Request { vec4 pos; vec4 vel; vec4 jit; vec4 color; vec4 life; uvec4 meta; vec4 extra; };

layout(std140, set = GPUP_SET, binding = 1) uniform GpuParams {
    mat4 vp;            // this frame's view-projection (jittered, as the depth buffer was drawn)
    vec4 planes[5];     // the view frustum's sides and near plane (xyz . p + w >= 0 inside)
    vec4 cam;           // xyz eye, w dt (s)
    vec4 fwd;           // xyz the view's forward axis, w time (s, wrapped)
    vec4 right;         // xyz the camera's right, w radians a render pixel
    vec4 up;            // xyz the camera's up, w 1 = the wind field is on
    vec4 wind;          // xyz the global wind (m/s), w turbulence scale
    vec4 misc;          // x requests, y particles to emit, z the pool's size, w 1 = the home tile's height map is valid
    vec4 screen;        // render width, height, 1/width, 1/height
    vec4 lp;            // xy the projection's [3][2], [2][2] (view depth = x / (depth + y)), z collisions on, w the frame's seed
    vec4 opt;           // x 1 = big puffs are drawn at half resolution, y from this radius on screen (render pixels)
    vec4 field;         // x vortons, y smoke lamps, z smoke quality (0 off, 1 low, 2 high)
    vec4 vort[64];      // pairs: (place, core radius), (axis x strength now, -) - engine/car_smoke.h vorton_velocity
    vec4 lamp[8];       // pairs: (place, reach), (colour x strength, -): small lights on smoke (tail lamps)
    vec4 fluid;         // xyz the corner of the smoke volume round a smoking car (smoke_volume.cpp: kSvCells cells of kSvCell m), w 1 = read its air
    vec4 fluid2;        // x 1 = tyre smoke is drawn with the baked flipbook, y 1 = the volume is drawn: a tyre-smoke particle hides inside it, z 1 = one hidden altogether is not listed for drawing
    vec4 fluid3;        // xyz the corner of the smoke volume's OUTER grid (the cloud: what is drawn as a volume reaches that far)
} P;

layout(set = GPUP_SET, binding = 15) uniform sampler3D u_sair;          // the air grid: xyz m/s against the day's wind, w heat
layout(set = GPUP_SET, binding = 16) uniform sampler2DArray u_book;     // the tyre smoke's flipbook (tools/smoke/make_flipbook.py)
// (GPUP_RO: `readonly` in the vertex shader - a storage buffer a vertex stage could write needs a device
//  feature, vertexPipelineStoresAndAtomics, that is not asked for; the validation layer, 2026-12-04)
#ifndef GPUP_RO
#define GPUP_RO
#endif
layout(std430, set = GPUP_SET, binding = 2) GPUP_RO buffer Parts   { Particle parts[]; };
layout(std430, set = GPUP_SET, binding = 3) buffer Dead    { uint dead[]; };
layout(std430, set = GPUP_SET, binding = 4) buffer Alive0  { uint alive0[]; };
layout(std430, set = GPUP_SET, binding = 5) buffer Alive1  { uint alive1[]; };
layout(std430, set = GPUP_SET, binding = 6) buffer Vis     { uvec2 vis[]; };       // (particle, sort bin) of those in view
layout(std430, set = GPUP_SET, binding = 7) GPUP_RO buffer Sorted  { uint sorted[]; };     // the drawn ones, far to near
// counters: 0 dead count, 1 / 2 alive in list 0 / 1, 3 in view, 4..6 the simulation's dispatch,
// 8..10 the sort's dispatch, 12..15 the full-resolution draw's arguments, 16 emitted this frame, 17 emits
// that found the pool empty, 18 collisions this frame, 19 died this frame, 20..23 the half-resolution draw's
layout(std430, set = GPUP_SET, binding = 8) buffer Counters { uint cnt[]; };
layout(std430, set = GPUP_SET, binding = 9) buffer Bins    { uint bins[]; };       // 0..2047 counts (0..1023 drawn at full resolution, 1024..2047 at half), 2048..4095 offsets
layout(std430, set = GPUP_SET, binding = 10) readonly buffer Requests { Request req[]; };

const uint kBins = 1024u;

// The smoke volume (engine/smoke_volume.h: keep in step): its cells, a cell's size (the inner grid, whose
// air the particles read), and how much of the smoke at a place is the volume's (1 inside the OUTER grid,
// 0 at its side faces and its top - outer_weight there).
const vec3  kSvCells = vec3(128.0, 48.0, 128.0);
const float kSvCell = 0.1;
float sv_inside(vec3 p) {
    vec3 e = kSvCells * (kSvCell * 4.0);
    vec3 q = (p - P.fluid3.xyz) / e;
    if (any(lessThanEqual(q, vec3(0.0))) || any(greaterThanEqual(q, vec3(1.0)))) return 0.0;
    float sx = min(q.x, 1.0 - q.x) * e.x / 5.0, sz = min(q.z, 1.0 - q.z) * e.z / 5.0;
    float sy = (1.0 - q.y) * e.y / 3.0;
    float t = clamp(min(sx, min(sy, sz)), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// A ball (centre p, radius r) that lies WHOLLY where sv_inside is 1: a tyre-smoke particle of the smoking car there
// is hidden altogether (gpu_particles.frag multiplies it by 1 - sv_inside), so it need not be listed, sorted
// or drawn at all (engine/smoke_volume.h hidden_whole: keep in step; 2026-12-04).
bool sv_hidden_whole(vec3 p, float r) {
    vec3 e = kSvCells * (kSvCell * 4.0);
    vec3 lo = P.fluid3.xyz + vec3(5.0 + r, r, 5.0 + r), hi = P.fluid3.xyz + e - vec3(5.0 + r, 3.0 + r, 5.0 + r);
    return all(greaterThan(p, lo)) && all(lessThan(p, hi));
}

// The kinds (engine/gpu_particles.h Kind).
const int K_SMOKE = 0, K_DUST = 1, K_SPARK = 2, K_DEBRIS = 3, K_EXHAUST = 4, K_SPRAY = 5, K_FLAME = 6, K_TYRE = 7;

int   gp_kind(Particle q)  { return int(q.info.y + 0.5) & 15; }
int   gp_flags(Particle q) { return int(q.info.y + 0.5) >> 4; }

#endif
