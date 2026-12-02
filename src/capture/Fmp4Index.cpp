#include "capture/Fmp4Index.h"

#include <QFile>

#include <map>

namespace Fmp4Index {
namespace {

quint32 be32(const char* p)
{
    const auto* u = reinterpret_cast<const unsigned char*>(p);
    return (quint32(u[0]) << 24) | (quint32(u[1]) << 16) | (quint32(u[2]) << 8) | quint32(u[3]);
}
quint64 be64(const char* p)
{
    return (quint64(be32(p)) << 32) | be32(p + 4);
}

// One box inside a buffer: [start, end) is the payload after the header.
struct Box {
    QByteArray type;
    qint64 start = 0;
    qint64 end = 0;
};

// Children of a box payload held in memory.
bool children(const QByteArray& buf, qint64 begin, qint64 end, std::vector<Box>& out)
{
    if (begin < 0 || begin > end || end > buf.size()) return false;
    qint64 off = begin;
    while (end - off >= 8) {
        quint64 size = be32(buf.constData() + off);
        qint64 header = 8;
        if (size == 1) {
            if (end - off < 16) return false;
            size = be64(buf.constData() + off + 8);
            header = 16;
        } else if (size == 0) {
            size = quint64(end - off);
        }
        // Compare unsigned against the room left: a 64-bit size above
        // INT64_MAX, turned negative by a signed cast, would otherwise pass
        // the check and walk the offset backwards (endless loop, reads before
        // begin).
        if (size < quint64(header) || size > quint64(end - off)) return false;
        out.push_back({ buf.mid(off + 4, 4), off + header, off + qint64(size) });
        off += qint64(size);
    }
    return off == end;
}

// Version of a full box (ISO 14496-12 FullBox: 1 byte version, 3 bytes
// flags) whose payload must hold `need0` bytes as version 0 or `need1` as
// version 1. A shorter payload or an unknown version is rejected before any
// field is read, so no read can run past the box (or the buffer).
bool fullBoxVersion(const QByteArray& buf, const Box& b, qint64 need0, qint64 need1, int& version)
{
    if (b.end - b.start < 4) return false;
    version = quint8(buf.constData()[b.start]);
    if (version > 1) return false;
    return b.end - b.start >= (version == 1 ? need1 : need0);
}

const Box* find(const std::vector<Box>& boxes, const char* type)
{
    for (const Box& b : boxes)
        if (b.type == type) return &b;
    return nullptr;
}

// Converted times stay below 2^32 seconds (~136 years) so every later sum
// (decode time + composition offset, anchor arithmetic in the exporter) fits
// in qint64 with room to spare; a replay segment is at most a minute long.
constexpr quint64 kMaxMediaSeconds = quint64(1) << 32;

bool to100ns(quint64 value, quint32 timescale, qint64& out)
{
    if (!timescale) return false;
    // Split to avoid overflow on long tracks: value * 1e7 / timescale.
    const quint64 whole = value / timescale, rest = value % timescale;
    if (whole > kMaxMediaSeconds) return false;
    out = qint64(whole * 10000000ull + rest * 10000000ull / timescale);
    return true;
}

struct TrackDefaults { quint32 duration = 0, size = 0, flags = 0; };

bool parseMoov(const QByteArray& moov, std::vector<Track>& tracks,
               std::map<quint32, TrackDefaults>& defaults)
{
    std::vector<Box> top;
    if (!children(moov, 0, moov.size(), top)) return false;
    for (const Box& trak : top) {
        if (trak.type == "mvex") {
            std::vector<Box> mv;
            if (!children(moov, trak.start, trak.end, mv)) return false;
            for (const Box& trex : mv) {
                if (trex.type != "trex" || trex.end - trex.start < 24) continue;
                const char* p = moov.constData() + trex.start;
                TrackDefaults& d = defaults[be32(p + 4)];
                d.duration = be32(p + 12);
                d.size = be32(p + 16);
                d.flags = be32(p + 20);
            }
            continue;
        }
        if (trak.type != "trak") continue;
        std::vector<Box> tk;
        if (!children(moov, trak.start, trak.end, tk)) return false;
        Track t;
        // tkhd: track_ID follows the creation/modification times, 32-bit in
        // version 0 (offset 12) and 64-bit in version 1 (offset 20).
        if (const Box* tkhd = find(tk, "tkhd")) {
            int version = 0;
            if (!fullBoxVersion(moov, *tkhd, 16, 24, version)) return false;
            t.id = be32(moov.constData() + tkhd->start + (version == 1 ? 20 : 12));
        }
        const Box* mdia = find(tk, "mdia");
        if (!mdia) return false;
        std::vector<Box> md;
        if (!children(moov, mdia->start, mdia->end, md)) return false;
        // mdhd: timescale sits at the same offsets as tkhd's track_ID.
        if (const Box* mdhd = find(md, "mdhd")) {
            int version = 0;
            if (!fullBoxVersion(moov, *mdhd, 16, 24, version)) return false;
            t.timescale = be32(moov.constData() + mdhd->start + (version == 1 ? 20 : 12));
        }
        if (const Box* hdlr = find(md, "hdlr")) {
            // version/flags, pre_defined, handler_type: under 12 bytes the
            // type would be taken from whatever box follows.
            if (hdlr->end - hdlr->start < 12) return false;
            const QByteArray h = moov.mid(hdlr->start + 8, 4);
            t.video = h == "vide";
            t.audio = h == "soun";
        }
        if (!t.id || !t.timescale) return false;
        tracks.push_back(std::move(t));
    }
    return !tracks.empty();
}

} // namespace

bool read(const QString& path, std::vector<Track>& tracks, QString* why)
{
    const auto fail = [&](const QString& reason) {
        if (why) *why = reason;
        tracks.clear();
        return false;
    };
    tracks.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("cannot open"));
    const qint64 fileSize = f.size();
    std::map<quint32, TrackDefaults> defaults;
    std::map<quint32, quint64> decodeTime;   // running decode time per track (track units)
    bool haveMoov = false, haveMoof = false;
    quint64 totalSamples = 0;   // all tracks together, capped at kMaxSamplesPerFile
    qint64 off = 0;
    while (fileSize - off >= 8) {
        if (!f.seek(off)) return fail(QStringLiteral("seek failed"));
        const QByteArray hdr = f.read(16);
        if (hdr.size() < 8) return fail(QStringLiteral("short box header"));
        quint64 size = be32(hdr.constData());
        qint64 header = 8;
        if (size == 1) {
            if (hdr.size() < 16) return fail(QStringLiteral("short large box header"));
            size = be64(hdr.constData() + 8);
            header = 16;
        } else if (size == 0) {
            size = quint64(fileSize - off);
        }
        // Unsigned compare with the bytes left (as in children()): a size past
        // INT64_MAX must not turn negative and step the walk backwards.
        if (size < quint64(header) || size > quint64(fileSize - off))
            return fail(QStringLiteral("box at %1 runs past the end of the file").arg(off));
        const QByteArray type = hdr.mid(4, 4);
        // Only metadata boxes are loaded; a moof is a few hundred bytes.
        if (type == "moov" || type == "moof") {
            if (size > 16u * 1024u * 1024u) return fail(QStringLiteral("oversized %1").arg(QString::fromLatin1(type)));
            if (!f.seek(off + header)) return fail(QStringLiteral("seek failed"));
            const QByteArray body = f.read(qint64(size) - header);
            if (body.size() != qint64(size) - header) return fail(QStringLiteral("short read"));
            if (type == "moov") {
                // A second moov would append duplicate tracks to the index.
                if (haveMoov) return fail(QStringLiteral("duplicate moov"));
                if (!parseMoov(body, tracks, defaults)) return fail(QStringLiteral("malformed moov"));
                haveMoov = true;
            } else {
                if (!haveMoov) return fail(QStringLiteral("moof before moov"));
                haveMoof = true;
                std::vector<Box> trafs;
                if (!children(body, 0, body.size(), trafs)) return fail(QStringLiteral("malformed moof"));
                for (const Box& traf : trafs) {
                    if (traf.type != "traf") continue;
                    std::vector<Box> parts;
                    if (!children(body, traf.start, traf.end, parts)) return fail(QStringLiteral("malformed traf"));
                    const Box* tfhd = find(parts, "tfhd");
                    if (!tfhd || tfhd->end - tfhd->start < 8) return fail(QStringLiteral("traf without tfhd"));
                    const char* h = body.constData() + tfhd->start;
                    const quint32 hflags = be32(h) & 0xffffff;
                    const quint32 trackId = be32(h + 4);
                    Track* track = nullptr;
                    for (Track& t : tracks) if (t.id == trackId) track = &t;
                    if (!track) return fail(QStringLiteral("fragment for unknown track %1").arg(trackId));
                    TrackDefaults d = defaults[trackId];
                    qint64 p = 8;
                    qint64 base = off;   // default: the moof itself
                    const auto need = [&](qint64 n) { return tfhd->start + p + n <= tfhd->end; };
                    if (hflags & 0x1) {
                        if (!need(8)) return fail(QStringLiteral("short tfhd"));
                        // Keep base inside the file so base plus a 32-bit
                        // data offset (trun) cannot overflow qint64.
                        const quint64 explicitBase = be64(h + p);
                        if (explicitBase > quint64(fileSize))
                            return fail(QStringLiteral("tfhd base offset outside the file"));
                        base = qint64(explicitBase);
                        p += 8;
                    }
                    if (hflags & 0x2) { if (!need(4)) return fail(QStringLiteral("short tfhd")); p += 4; }
                    if (hflags & 0x8) { if (!need(4)) return fail(QStringLiteral("short tfhd")); d.duration = be32(h + p); p += 4; }
                    if (hflags & 0x10) { if (!need(4)) return fail(QStringLiteral("short tfhd")); d.size = be32(h + p); p += 4; }
                    if (hflags & 0x20) { if (!need(4)) return fail(QStringLiteral("short tfhd")); d.flags = be32(h + p); p += 4; }
                    if (const Box* tfdt = find(parts, "tfdt")) {
                        // baseMediaDecodeTime: 32-bit (v0) or 64-bit (v1) after version/flags.
                        int version = 0;
                        if (!fullBoxVersion(body, *tfdt, 8, 12, version))
                            return fail(QStringLiteral("short tfdt"));
                        const char* t = body.constData() + tfdt->start;
                        decodeTime[trackId] = version == 1 ? be64(t + 4) : be32(t + 4);
                    }
                    qint64 dataPos = base;
                    for (const Box& trun : parts) {
                        if (trun.type != "trun") continue;
                        const char* r = body.constData() + trun.start;
                        const qint64 len = trun.end - trun.start;
                        if (len < 8) return fail(QStringLiteral("short trun"));
                        const int version = quint8(r[0]);
                        if (version > 1) return fail(QStringLiteral("unsupported trun version %1").arg(version));
                        const quint32 rflags = be32(r) & 0xffffff;
                        const quint32 count = be32(r + 4);
                        // When every per-sample field comes from the defaults an
                        // entry takes zero bytes, so the length check below does
                        // not bound count, and a zero default size does not bound
                        // it against the file either. Cap the expanded index
                        // before looping or allocating.
                        if (count > kMaxSamplesPerFile - totalSamples)
                            return fail(QStringLiteral("more than %1 samples").arg(kMaxSamplesPerFile));
                        totalSamples += count;
                        qint64 q = 8;
                        if (rflags & 0x1) { if (q + 4 > len) return fail(QStringLiteral("short trun")); dataPos = base + qint32(be32(r + q)); q += 4; }
                        quint32 firstFlags = d.flags;
                        const bool hasFirst = rflags & 0x4;
                        if (hasFirst) { if (q + 4 > len) return fail(QStringLiteral("short trun")); firstFlags = be32(r + q); q += 4; }
                        const qint64 per = ((rflags & 0x100) ? 4 : 0) + ((rflags & 0x200) ? 4 : 0)
                                         + ((rflags & 0x400) ? 4 : 0) + ((rflags & 0x800) ? 4 : 0);
                        if (per * qint64(count) > len - q) return fail(QStringLiteral("trun entries past its end"));
                        for (quint32 i = 0; i < count; ++i) {
                            quint32 dur = d.duration, sz = d.size, fl = (i == 0 && hasFirst) ? firstFlags : d.flags;
                            qint64 cto = 0;
                            if (rflags & 0x100) { dur = be32(r + q); q += 4; }
                            if (rflags & 0x200) { sz = be32(r + q); q += 4; }
                            if (rflags & 0x400) { fl = be32(r + q); q += 4; }
                            if (rflags & 0x800) { const quint32 c = be32(r + q); cto = version == 0 ? qint64(c) : qint64(qint32(c)); q += 4; }
                            // base is inside the file and each step is bounded by
                            // this check, so dataPos never overflows.
                            if (dataPos < 0 || dataPos > fileSize || qint64(sz) > fileSize - dataPos)
                                return fail(QStringLiteral("sample data outside the file"));
                            Sample s;
                            s.offset = dataPos;
                            s.size = sz;
                            const quint64 dts = decodeTime[trackId];
                            qint64 dtsTime = 0, ctoTime = 0;
                            if (!to100ns(dts, track->timescale, dtsTime)
                                || !to100ns(quint64(cto >= 0 ? cto : -cto), track->timescale, ctoTime)
                                || !to100ns(dur, track->timescale, s.duration)
                                || quint64(dur) > ~quint64(0) - dts)
                                return fail(QStringLiteral("sample time out of range"));
                            s.time = cto >= 0 ? dtsTime + ctoTime : dtsTime - ctoTime;
                            s.sync = !(fl & 0x10000);   // sample_is_non_sync_sample
                            track->samples.push_back(s);
                            decodeTime[trackId] = dts + dur;
                            dataPos += sz;
                        }
                    }
                }
            }
        }
        off += qint64(size);
    }
    if (!haveMoov) return fail(QStringLiteral("no moov"));
    if (!haveMoof) return fail(QStringLiteral("not a fragmented MP4"));
    return true;
}

bool readPayload(const QString& path, const Sample& sample, QByteArray& out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(sample.offset))
        return false;
    out = f.read(sample.size);
    return out.size() == qint64(sample.size);
}

bool lengthPrefixedToAnnexB(QByteArray& sample)
{
    char* p = sample.data();
    const qint64 n = sample.size();
    qint64 off = 0;
    while (off + 4 <= n) {
        const quint32 len = be32(p + off);
        if (len == 0 || off + 4 + qint64(len) > n)
            return false;
        p[off] = 0; p[off + 1] = 0; p[off + 2] = 0; p[off + 3] = 1;
        off += 4 + qint64(len);
    }
    return off == n;
}

} // namespace Fmp4Index
