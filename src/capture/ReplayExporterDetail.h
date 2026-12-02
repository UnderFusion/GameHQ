#pragma once

// Internals of ReplayExporter exposed only so tests can drive the sample copy
// loop with a fake IMFSourceReader. Not part of the exporter's API.

#include <windows.h>

struct IMFSourceReader;
struct IMFSinkWriter;

namespace ReplayExporter::detail {

enum class CopyStatus { Ok, ReadFailed, WriteFailed };

// ReadSample may succeed with no sample and no end-of-stream or error flag
// (a stream tick for a gap, a format change). A few in a row are normal; a
// reader that keeps answering that way makes no progress and would spin the
// export worker forever, so this many consecutive empty reads is a failure.
inline constexpr int kMaxConsecutiveEmptyReads = 256;

// Copy every compressed sample of one stream into the output, shifting sample
// times by `offset` so the timeline stays continuous. The first sample of each
// segment is flagged as a discontinuity (each seg starts with IDR).
CopyStatus copySamples(IMFSourceReader* reader, DWORD srcStream, IMFSinkWriter* writer,
                       DWORD dstStream, LONGLONG offset, LONGLONG fallbackDur,
                       const char* what, LONGLONG& segMaxEnd, int& samples,
                       LONGLONG& lastTs, DWORD& lastLen);

} // namespace ReplayExporter::detail
