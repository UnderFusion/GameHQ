#pragma once

#include "input/SonyReportLayout.h"
#include "input/SupportedPads.h"

// Diagnostics only. The Sony providers already checked the HID collection and
// the decoder owns the offsets. A fixture describes a layout, never a physical
// connection, device identity, new button or binding.
namespace SonyCompatibility
{
using Family = SonyReportLayout::Family;

struct Rule {
    quint32 vendor;
    quint32 product;
    Family decoder;
    const char* id;
};

inline constexpr Rule kRules[] = {
    {SupportedPads::kSonyVid, SupportedPads::kDualSensePid, Family::DualSense, "sony.dualsense"},
};

// Exact shapes exercised through both sources in tst_rawinputflood. The
// production decoder is deliberately more permissive than this evidence.
struct Fixture {
    Family decoder;
    unsigned char reportId;
    int bytes;
};
inline constexpr Fixture kFixtures[] = {
    {Family::DualSense, 0x01, 64},
    {Family::DualSense, 0x01, 10},
    {Family::DualSense, 0x01, 78},
    {Family::DualSense, 0x31, 78},
};

struct Decision {
    const char* rule = "generic";
    const char* reason = "no-layout";
    const char* layout = "unknown";
    const char* evidence = "untested";
};

inline Decision explain(quint32 vendor, quint32 product, Family decoder,
                        unsigned char reportId, int bytes)
{
    const auto offsets = SonyReportLayout::locate(reportId, decoder, bytes);
    if (!offsets.valid() || bytes < offsets.buttons + 3 || bytes < offsets.axes + 4)
        return {};
    const Rule* match = nullptr;
    for (const Rule& rule : kRules) {
        if (vendor != rule.vendor || product != rule.product)
            continue;
        if (match || decoder != rule.decoder)
            return {"generic", "ambiguous"};
        match = &rule;
    }
    if (!match)
        return {"generic", "no-model-rule", offsets.variant};
    for (const auto& fixture : kFixtures) {
        if (fixture.decoder == decoder && fixture.reportId == reportId && fixture.bytes == bytes)
            return {match->id, "gamepad+model+shape", offsets.variant, "fixture"};
    }
    return {"generic", "unverified-shape", offsets.variant};
}
} // namespace SonyCompatibility
