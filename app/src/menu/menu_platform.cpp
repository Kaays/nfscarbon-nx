// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: menu_platform.h. The four-core mode is nfsmw-nx's (sdk/src/core/threading_switch.cpp, StevensND;
// banjo-nx, renut-nx, blur-nx and tekken6-nx before it), GPL-3.0.
#include "menu_platform.h"

#include <switch.h>

#include <sys/stat.h>

#include <bit>
#include <cstdio>
#include <cstring>

#include "forwarder_npdm.inc"  // kForwarderNpdm: 39-bit address space, cores 0-3, no program id yet

int ConsoleMenuLanguage() {
  u64 code = 0;
  SetLanguage language = SetLanguage_ENUS;
  if (R_FAILED(setInitialize())) {
    return 0;
  }
  if (R_SUCCEEDED(setGetSystemLanguage(&code))) {
    setMakeLanguage(code, &language);
  }
  setExit();
  switch (language) {
    case SetLanguage_FR:
    case SetLanguage_FRCA:
      return 1;
    case SetLanguage_DE:
      return 2;
    case SetLanguage_IT:
      return 3;
    case SetLanguage_ES:
    case SetLanguage_ES419:
      return 4;
    case SetLanguage_RU:
      return 6;
    case SetLanguage_PT:
    case SetLanguage_PTBR:
      return 7;
    case SetLanguage_JA:
      return 8;
    case SetLanguage_KO:
      return 9;
    case SetLanguage_ZHCN:
    case SetLanguage_ZHHANS:
      return 10;
    case SetLanguage_ZHTW:
    case SetLanguage_ZHHANT:
      return 11;
    default:
      return 0;
  }
}

int ProcessCores() {
  u64 mask = 0;
  if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0))) {
    return 0;
  }
  return std::popcount(mask & 0xF);
}

extern "C" int __system_argc;  // libnx: the NRO's path in argv[0]
extern "C" char** __system_argv;

namespace {

u64 ProgramId() {
  u64 program = 0;
  return R_SUCCEEDED(svcGetInfo(&program, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) ? program : 0;
}

// Whether 'program' is the id Sphaira's "Install Forwarder" gives a forwarder of this NRO (its source/owo.cpp): the first
// 8 bytes of the SHA-256 of the NRO's path written twice, as 05xxxxxxxxxxx000 or, in its native-game mode,
// 01xxxxxxxxxxx000 with bit 12 clear; the path with "sdmc:" and without.
bool SphairaForwarderOfThisNro(u64 program) {
  if (__system_argc <= 0 || !__system_argv || !__system_argv[0] || !__system_argv[0][0]) {
    return false;
  }
  const std::string path = __system_argv[0];
  const std::string rooted = path.rfind("sdmc:", 0) == 0 ? path.substr(5) : path;
  for (const std::string& p : {std::string("sdmc:") + rooted, rooted}) {
    const std::string hashed = p + p;
    u64 digest[4] = {};
    sha256CalculateHash(digest, hashed.data(), hashed.size());
    if (program == (0x0500000000000000ull | (digest[0] & 0x00FFFFFFFFFFF000ull)) ||
        program == (0x0100000000000000ull | (digest[0] & 0x00FFFFFFFFFFE000ull))) {
      return true;
    }
  }
  return false;
}

// 01... are the system's and the retail games' ids; a forwarder's is 05... or what its maker chose.
bool IsForwarder(u64 program) {
  return program != 0 && ((program >> 56) != 0x01 || SphairaForwarderOfThisNro(program));
}

}  // namespace

bool StartedFromForwarder() {
  static const bool forwarder = IsForwarder(ProgramId());
  return forwarder;
}

FourCores ApplyFourCoreMode(bool on, std::string& path) {
  path.clear();
  const u64 program = ProgramId();
  if (!StartedFromForwarder()) {
    return on && ProcessCores() >= 4 ? FourCores::kAlready : FourCores::kNotForwarder;
  }
  unsigned char npdm[sizeof(kForwarderNpdm)];  // with this program id in ACI0 and in ACID's range
  std::memcpy(npdm, kForwarderNpdm, sizeof(npdm));
  std::memcpy(npdm + kForwarderNpdmAci0 + 0x10, &program, 8);
  std::memcpy(npdm + kForwarderNpdmAcid + 0x210, &program, 8);
  std::memcpy(npdm + kForwarderNpdmAcid + 0x218, &program, 8);
  char title[64], dir[96], file[128];
  std::snprintf(title, sizeof(title), "sdmc:/atmosphere/contents/%016lX", static_cast<unsigned long>(program));
  std::snprintf(dir, sizeof(dir), "%s/exefs", title);
  std::snprintf(file, sizeof(file), "%s/main.npdm", dir);
  path = file;
  bool ours = false, other = false;
  if (FILE* f = std::fopen(file, "rb")) {
    unsigned char have[sizeof(npdm) + 1];
    const size_t n = std::fread(have, 1, sizeof(have), f);
    std::fclose(f);
    ours = n == sizeof(npdm) && std::memcmp(have, npdm, sizeof(npdm)) == 0;
    other = !ours;
  }
  if (!on) {
    if (!ours) {
      return FourCores::kNothing;  // someone else's file is left alone
    }
    return std::remove(file) == 0 ? FourCores::kRemoved : FourCores::kFailed;
  }
  if (ours) {
    return FourCores::kInPlace;
  }
  if (ProcessCores() >= 4 || other) {
    return FourCores::kAlready;  // its own NPDM, or the player's file, says so
  }
  mkdir("sdmc:/atmosphere", 0777);
  mkdir("sdmc:/atmosphere/contents", 0777);
  mkdir(title, 0777);
  mkdir(dir, 0777);
  FILE* f = std::fopen(file, "wb");
  const bool ok = f && std::fwrite(npdm, 1, sizeof(npdm), f) == sizeof(npdm);
  const bool closed = f && std::fclose(f) == 0;
  if (!ok || !closed) {
    std::remove(file);  // half an NPDM would keep the forwarder from starting
    return FourCores::kFailed;
  }
  return FourCores::kWritten;
}
