#pragma once
// Identity of the native renderer bank set this executable's catalogs expect
// (542 .nmd/.nim, BUILD 142..161). data.sm64ds must carry exactly this set.
// Same value as BANK_SET_SHA256/BANK_COUNT in tools/native_renderer/bank_cook.py:
// sha256 over the banks sorted by name of (name + NUL + sha256(bank)).
#include <cstdint>
#ifdef SM64DS_TEST_NATIVE_BANK_SET
#include SM64DS_TEST_NATIVE_BANK_SET  // host tests: a synthetic set
#else
namespace native_bank_set {
inline constexpr uint32_t count = 542;
inline constexpr char sha256_hex[65] = "aafffb633f8b214cda380aef994e1f98515f2bfdadb3c2edc5c69f656c7f6015";
inline constexpr unsigned char sha256[32] = {
    0xaa,0xff,0xfb,0x63,0x3f,0x8b,0x21,0x4c,0xda,0x38,0x0a,0xef,0x99,0x4e,0x1f,0x98,
    0x51,0x5f,0x2b,0xfd,0xad,0xb3,0xc2,0xed,0xc5,0xc6,0x9f,0x65,0x6c,0x7f,0x60,0x15};
} // namespace native_bank_set
#endif
