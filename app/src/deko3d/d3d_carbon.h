// Carbon's Direct3D device (XDK 2.0.4011), for the deko3d renderer (docs/deko3d-port.md).
//
// Work in progress: nothing includes this yet. Offsets were read from Carbon's own image (USA addresses below);
// "probable" marks the ones only inferred from the layout around them, still to be checked against their setter.
//
// Carbon's device has the newer layout of the base's reference game (Beautiful Katamari, 2.0.5632: dirty masks at
// +0x00, the ring at +0x30), not Most Wanted's (2.0.2135: the ring at +0x00, the masks at +0x10). Against Katamari's
// title update 3 (renut_nx_ultimate_base, gpu/d3d/d3d.h) the public part is 0x80 lower (shorter render state tables)
// and the bound objects 0x110 lower, and the fields past them (ring end, Swap bookkeeping) 0x160 lower: the same three
// shifts wherever a field could be checked against its setter.
#pragma once

#include <cstdint>

namespace nfscarbon::d3d {

// Direct3D_CreateDevice (826E0328) asks 826E00E8 for 0x5600 bytes aligned to 0x80.
constexpr uint32_t kDeviceSize = 0x5600;
constexpr uint32_t kDeviceAlignment = 0x80;

// --- Public part (DrawIndexedVertices 826DF0E8 flushes it group by group) ---
constexpr uint32_t kPending = 0x0000;               // u64[5] dirty masks: VS constants, PS constants, fetch and
                                                    // groups 0x2000/0x2100/0x2180/0x2200, 0x2280, 0x2300/0x2380
constexpr uint32_t kPredicatedPendingMask = 0x0028; // u64, ANDed with mask [2] before the 0x2100 group
constexpr uint32_t kRing = 0x0030;                  // last word written
constexpr uint32_t kRingGuarantee = 0x0038;         // room checked before a draw packet
constexpr uint32_t kRenderStateCalls = 0x0040;      // probable: Set/Get render and sampler state tables up to 0x400

constexpr uint32_t kConstants = 0x0400;
constexpr uint32_t kTextureFetch = 0x0400;          // [26] x 24 bytes (probable: kConstants + 0)
constexpr uint32_t kVertexFetch = 0x0670;           // [18] x 8 bytes (SetStreamSource 826D91C0 writes +0x674 + n*8)
constexpr uint32_t kVertexShaderF = 0x0700;         // [256][4] floats (flushed as register 0x4000)
constexpr uint32_t kPixelShaderF = 0x1700;          // [256][4] floats (register 0x4400)
constexpr uint32_t kShaderBools = 0x2700;           // VS then PS booleans (register 0x4900)
constexpr uint32_t kClipPlanes = 0x27A0;            // probable: [6][4] floats, just below the packets

constexpr uint32_t kDestinationPacket = 0x2800;     // registers 0x2000..
constexpr uint32_t kWindowPacket = 0x2840;          // probable: 0x2080..
constexpr uint32_t kValuesPacket = 0x284C;          // 0x2100..
constexpr uint32_t kProgramPacket = 0x28A0;         // 0x2180..
constexpr uint32_t kControlPacket = 0x28B4;         // 0x2200..
constexpr uint32_t kTessellatorPacket = 0x28E4;     // 0x2280..
constexpr uint32_t kMiscPacket = 0x2938;            // 0x2300..
constexpr uint32_t kPointPacket = 0x29D0;           // 0x2380..

// --- Private part ---
constexpr uint32_t kCreationThreadId = 0x2A08;      // the device's setup (826FFA30) stores GetCurrentThreadId() here
constexpr uint32_t kIsTitleProcess = 0x2A0C;        // and the process type test next to it
constexpr uint32_t kRptrWriteback = 0x2A10;         // -> the CP read pointer (nobody writes it here: carbon_d3d_ring.cpp)
constexpr uint32_t kFenceTag = 0x2A1C;              // current fence (Fence 826DB748 advances it)
constexpr uint32_t kFenceDone = 0x2A20;             // probable: last completed fence (read next to kFenceTag)
constexpr uint32_t kSwapFenceTag = 0x2A30;          // written by the fence paths (826DC200, 82702040); Katamari's 0x2AB0 less 0x80
constexpr uint32_t kFlags = 0x2A3C;                 // 4 flag bytes; +3 bit 0x40 set during tiling (BeginTiling 826F19A8)
constexpr uint32_t kSwapFlags = 0x2A3D;             // read and written by Swap 826E3A28 (Katamari's 0x2ABD less 0x80)
constexpr uint32_t kStreamFrequency = 0x2D20;       // probable: u8[16], read by SetStreamSource next to the stride
constexpr uint32_t kVertexDeclaration = 0x2D14;     // stored next to CreateVertexDeclaration (826E5C18)
constexpr uint32_t kMaxAnisotropy = 0x2D96;         // probable: u8[26], read by SetTexture (826E3098)
constexpr uint32_t kZFilter = 0x2DB0;               // probable: u8[26], 26 bytes after it

constexpr uint32_t kIndexBuffer = 0x2F7C;           // SetIndices 826D9370
constexpr uint32_t kRenderTargets = 0x2F80;         // [4], SetRenderTarget 826D9440
constexpr uint32_t kDepthStencil = 0x2F90;          // SetDepthStencilSurface 826D9778
constexpr uint32_t kStreamSources = 0x2F94;         // [16] vertex buffers, SetStreamSource 826D91C0
constexpr uint32_t kStreamStrides = 0x2FD8;         // u8[16], stride / 4, same function and BeginVertices
constexpr uint32_t kTextures = 0x2FE8;              // [26], the game's inline SetTexture (8250D3A0)
constexpr uint32_t kViewport = 0x3050;              // floats x, y, width, height, min Z, max Z (SetViewport 826D90B8)
constexpr uint32_t kPixelShader = 0x307C;           // SetPixelShader 826E55D0
constexpr uint32_t kVertexShader = 0x3080;          // SetVertexShader 826E5A10
constexpr uint32_t kPredication = 0x308C;           // tile predicate of the draws that follow; BeginTiling sets it
// The leading part the draw, clear and resolve paths read, up to and including the predicate.
constexpr uint32_t kSnapshotSize = 0x3090;
constexpr uint32_t kTilingSurfaces = 0x30A0;        // [5] render targets and depth when tiling began
constexpr uint32_t kTileCount = 0x30B4;             // BeginTiling
constexpr uint32_t kTileRects = 0x30B8;             // [15] {x1, y1, x2, y2}, copied by BeginTiling
constexpr uint32_t kTileOrigins = 0x31A8;           // [15] {x1, y1} rounded down to 32
constexpr uint32_t kVerticesRingEnd = 0x3314;       // BeginVertices stores it, EndVertices (826DE6B8) restores the ring
constexpr uint32_t kCommandBuffer = 0x3354;         // the command buffer being recorded (826F7060 sets it; the ring
                                                    // paths read it)
constexpr uint32_t kDeferredRelease = 0x335C;       // {write, end} of the list of objects to release after a fence
constexpr uint32_t kFrontBuffer = 0x3884;           // Swap copies 0x34 bytes of the front buffer texture here
constexpr uint32_t kPresentFenceTag = 0x38E4;       // Swap stores the fence of the frame it presents
constexpr uint32_t kSwapCount = 0x3F38;             // +1 at the start of every Swap
// Direct3D_CreateDevice stores the constant 0x04000001 here before the setup, whatever its behavior flags argument
// (Katamari's arg-4 word at 0x56F8 less 0x160). A renderer that builds the device itself writes the same.
constexpr uint32_t kBehaviorFlags = 0x5598;
constexpr uint32_t kBehaviorFlagsValue = 0x04000001;

// Still to find: the render state tables' exact size (the set calls run 0x40..0x214, 97 or 98 states).

constexpr uint32_t kTextureSlots = 26;
constexpr uint32_t kVertexFetchSlots = 18;
constexpr uint32_t kMaxStreams = 16;
constexpr uint32_t kMaxRenderTargets = 4;

static_assert(kVertexFetch == kConstants + 0x270);
static_assert(kVertexShaderF == kConstants + 0x300);
static_assert(kStreamStrides == kStreamSources + kMaxStreams * 4 + 4);
static_assert(kViewport == kTextures + kTextureSlots * 4);
static_assert(kTileOrigins == kTileRects + 15 * 16);
static_assert(kPredication + 4 == kSnapshotSize);

}  // namespace nfscarbon::d3d
