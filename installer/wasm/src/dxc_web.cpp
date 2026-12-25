// DXC in the browser for the installer page (wasm/dxc_web.*): one shader's HLSL to the SPIR-V the PC chain makes from it.
// After nfsmw-nx's shaders/wasm/dxc_web.cpp (StevensND, GPL-3.0); the arguments and the version (v1.8.2407) are those of
// tools/deko3d_game_shaders.sh's: app/thirdparty/reblue-XenosRecomp/XenosRecomp/dxc_compiler.cpp with SPIR-V for deko3d, and
// tools/deko3d_tools.sh's dxc-bin. So the SPIR-V is the same, byte for byte. build_wasm.sh builds it.
#include <emscripten/emscripten.h>

#include <cstdio>
#include <string>

#include "dxc/Support/WinIncludes.h"
#include "dxc/dxcapi.h"

namespace {
CComPtr<IDxcCompiler3> g_compiler;
CComPtr<IDxcBlob> g_spirv;
std::string g_messages;
}  // namespace

extern "C" {

// The SPIR-V's size, or a negative number (dxc_messages() says why).
EMSCRIPTEN_KEEPALIVE int dxc_compile(const char *hlsl, size_t size, int pixel) {
  g_spirv.Release();
  g_messages.clear();
  if (!g_compiler && FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&g_compiler)))) return -1;
  LPCWSTR args[] = {pixel ? L"-T ps_6_0" : L"-T vs_6_0", L"-HV 2021",     L"-all-resources-bound", L"-spirv",
                    L"-fvk-use-dx-layout",               L"-DBANJO_DEKO3D", L"-Qstrip_debug",        L"-DRENUT_RECOMP"};
  DxcBuffer source{};
  source.Ptr = hlsl;
  source.Size = size;
  CComPtr<IDxcResult> result;
  if (FAILED(g_compiler->Compile(&source, args, UINT32(sizeof(args) / sizeof(args[0])), nullptr, IID_PPV_ARGS(&result))))
    return -2;
  CComPtr<IDxcBlobUtf8> messages;
  if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&messages), nullptr)) && messages &&
      messages->GetStringLength())
    g_messages = messages->GetStringPointer();
  HRESULT status = S_OK;
  result->GetStatus(&status);
  if (FAILED(status)) return -3;
  if (FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&g_spirv), nullptr)) || !g_spirv) return -4;
  return int(g_spirv->GetBufferSize());
}
EMSCRIPTEN_KEEPALIVE const void *dxc_spirv() { return g_spirv ? g_spirv->GetBufferPointer() : nullptr; }
EMSCRIPTEN_KEEPALIVE const char *dxc_messages() { return g_messages.c_str(); }

}  // extern "C"
