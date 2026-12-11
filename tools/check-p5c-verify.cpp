// P5c HAL independent-verifier test driver
// (tools/check-p5c-verify.sh). Fixtures are hand-built by
// tools/check-p5c-fixture.py from the HAL ABI contract; no HAL
// implementation code is involved on either side.
//
// Cases:
//   1. good.apk with forced target+manifest: whole APK passes and
//      every hal line PASSes.
//   2. good.apk unforced: HAL auto-detected via td_hal_targets.
//   3. slot-zero.apk: FAIL naming the native submit slot + null.
//   4. desc-nonnull.apk: FAIL naming descriptor[3] terminator.
//   5. good.apk + bad.mk (activity manifest, native expected):
//      FAIL naming the manifest target mismatch.
//   6. direct-impl.apk: FAIL naming app_main -> impl direct call.
//   7. Sample APK (no HAL) unforced: passes, hal skipped line.
//   8. Sample APK forced: FAIL naming missing td_hal_targets.
//   9. good.apk + missing manifest file: FAIL naming manifest.
//
// Usage: check-p5c-verify <fixture-dir> <sample.apk>
#include "../src/verify/apk_dex_verify.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;
void expect(bool cond, const std::string& what) {
    std::printf("%s %s\n", cond ? "PASS" : "FAIL", what.c_str());
    if (!cond) failures++;
}
bool anyLineContains(const aster::verify::Report& r,
                     const std::string& s) {
    for (auto& l : r.lines)
        if (l.find(s) != std::string::npos) return true;
    return false;
}
bool anyHalFail(const aster::verify::Report& r) {
    for (auto& l : r.lines)
        if (l.rfind("FAIL ", 0) == 0 &&
            l.find(" hal ") != std::string::npos)
            return true;
    return false;
}
void dumpHal(const char* what, const aster::verify::Report& r) {
    std::printf("== %s (ok=%s) ==\n", what, r.ok ? "true" : "false");
    for (auto& l : r.lines)
        if (l.find(" hal ") != std::string::npos ||
            l.rfind("FAIL ", 0) == 0)
            std::printf("  %s\n", l.c_str());
}

using aster::verify::HalExpect;
using aster::verify::verifyApk;

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: check-p5c-verify <fixture-dir> "
                    "<sample.apk>\n");
        return 2;
    }
    const std::string dir = argv[1];
    const std::string sample = argv[2];
    HalExpect native{"android-native-aarch64", dir + "/good.mk"};

    // 1. Good fixture, forced target + manifest.
    {
        auto r = verifyApk(dir + "/good.apk", "", native);
        dumpHal("good.apk forced native + good.mk", r);
        expect(r.ok, "good fixture APK passes whole verification");
        expect(!anyHalFail(r), "good fixture has no hal FAIL line");
        expect(anyLineContains(
                   r, "PASS elf[lib/arm64-v8a/libapp.so] hal ops "
                      "td_hal_ops_table_android_native[submit]"),
               "native submit slot PASS line present");
        expect(anyLineContains(r, "hal descriptor[3] terminator"),
               "descriptor terminator line present");
        expect(anyLineContains(r, "PASS") &&
                   anyLineContains(r, "hal manifest:") &&
                   anyLineContains(r, "agrees with descriptors"),
               "manifest agreement PASS line present");
        expect(anyLineContains(r, "hal wrapper usage") &&
                   anyLineContains(r, "td_hal_init called"),
               "wrapper usage line present");
    }
    // 2. Good fixture, unforced (auto-detect).
    {
        auto r = verifyApk(dir + "/good.apk");
        dumpHal("good.apk unforced", r);
        expect(r.ok && !anyHalFail(r),
               "unforced good fixture auto-detects HAL and passes");
    }
    // 3. Slot zeroed (relocation dropped).
    {
        auto r = verifyApk(dir + "/slot-zero.apk", "", native);
        dumpHal("slot-zero.apk", r);
        expect(!r.ok, "slot-zero fixture FAILs");
        expect(anyLineContains(
                   r, "FAIL elf[lib/arm64-v8a/libapp.so] hal ops "
                      "td_hal_ops_table_android_native[submit]") &&
                   anyLineContains(r, "td_hal_impl_android_native_"
                                      "submit") &&
                   anyLineContains(r, "actual null"),
               "slot-zero FAIL names table, slot, expected impl, "
               "actual null");
    }
    // 4. Descriptor terminator not NULL.
    {
        auto r = verifyApk(dir + "/desc-nonnull.apk", "", native);
        dumpHal("desc-nonnull.apk", r);
        expect(!r.ok, "desc-nonnull fixture FAILs");
        expect(anyLineContains(r, "FAIL") &&
                   anyLineContains(r, "hal descriptor[3] "
                                      "terminator") &&
                   anyLineContains(r, "not NULL"),
               "desc-nonnull FAIL names descriptor[3] terminator");
    }
    // 5. Manifest target mismatch.
    {
        HalExpect bad{"android-native-aarch64", dir + "/bad.mk"};
        auto r = verifyApk(dir + "/good.apk", "", bad);
        dumpHal("good.apk + bad.mk", r);
        expect(!r.ok, "manifest mismatch FAILs");
        expect(anyLineContains(r, "hal manifest") &&
                   anyLineContains(r, "android-activity-aarch64") &&
                   anyLineContains(r, "android-native-aarch64"),
               "manifest FAIL names both targets");
    }
    // 6. Upper layer calls impl directly.
    {
        auto r = verifyApk(dir + "/direct-impl.apk", "", native);
        dumpHal("direct-impl.apk", r);
        expect(!r.ok, "direct-impl fixture FAILs");
        expect(anyLineContains(r, "hal wrapper call sites") &&
                   anyLineContains(r, "app_main") &&
                   anyLineContains(r, "td_hal_impl_common_alloc"),
               "direct-impl FAIL names caller and callee");
    }
    // 7. Sample APK without HAL, unforced: no hal FAIL, skip line.
    {
        auto r = verifyApk(sample);
        dumpHal("sample.apk unforced", r);
        expect(r.ok, "sample APK still passes unforced");
        expect(!anyHalFail(r), "sample APK has no hal FAIL line");
        expect(anyLineContains(r, "hal targets") &&
                   anyLineContains(r, "skipped"),
               "sample APK hal skip line present");
    }
    // 8. Sample APK forced: td_hal_targets missing FAIL.
    {
        auto r = verifyApk(sample, "", native);
        dumpHal("sample.apk forced", r);
        expect(!r.ok, "forced sample APK FAILs");
        expect(anyLineContains(r, "FAIL") &&
                   anyLineContains(r, "hal targets") &&
                   anyLineContains(r, "td_hal_targets symbol "
                                      "missing"),
               "forced FAIL names missing td_hal_targets");
    }
    // 9. Manifest file missing.
    {
        HalExpect miss{"android-native-aarch64",
                       dir + "/no-such.mk"};
        auto r = verifyApk(dir + "/good.apk", "", miss);
        dumpHal("good.apk + missing manifest", r);
        expect(!r.ok, "missing manifest FAILs");
        expect(anyLineContains(r, "hal manifest") &&
                   anyLineContains(r, "cannot open manifest"),
               "missing manifest FAIL names the manifest");
    }

    std::printf("%s check-p5c-verify (%d failure(s))\n",
                failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
