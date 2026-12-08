// Exercise the production worker with storage faults, without a GPU or VFS.
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>

struct idJobList {};
struct idJobContext { void *data; };
static std::string inputBytes, writtenBytes;
static int reads, writes;
enum Fault { None, Missing, FirstRead, Persist, SecondRead, ReadbackMismatch };
static Fault fault;
namespace openq4 {
enum class DurableReadResult { Missing, Present, Failed };
static DurableReadResult DurableReadExact(const std::string &path, size_t maxBytes,
    std::string &bytes, std::string &error) {
    ++reads;
    const size_t expectedBudget = reads == 1 ? size_t(256 * 1024) : writtenBytes.size();
    if (path != "preview.jpg.tmp" || maxBytes != expectedBudget) return DurableReadResult::Failed;
    if (reads == 1 && fault == Missing) return DurableReadResult::Missing;
    if ((reads == 1 && fault == FirstRead) || (reads == 2 && fault == SecondRead)) {
        error = "injected read failure";
        return DurableReadResult::Failed;
    }
    bytes = reads == 1 ? inputBytes : writtenBytes;
    if (bytes.size() > maxBytes) {
        error = "read exceeded budget";
        return DurableReadResult::Failed;
    }
    if (reads == 2 && fault == ReadbackMismatch) bytes.back() ^= 1;
    return DurableReadResult::Present;
}
static bool DurableReplaceExact(const std::string &path, const std::string &bytes, std::string &error) {
    ++writes;
    if (path != "preview.jpg.tmp") return false;
    if (fault == Persist) { error = "injected sync failure"; return false; }
    writtenBytes = bytes;
    return true;
}
}
#include "CheckpointPreviewUnderTest.inc"

static bool Check(const std::string &bytes, Fault injected, bool expected, int expectedWrites) {
    inputBytes = bytes;
    writtenBytes.clear();
    reads = writes = 0;
    fault = injected;
    sessionSavePreviewJob_t preview;
    preview.path = "preview.jpg.tmp";
    Session_PersistCheckpointPreview({ &preview });
    return preview.success == expected && writes == expectedWrites &&
        (!expected || (reads == 2 && writtenBytes == inputBytes)) &&
        (expected || !preview.error.empty());
}
int main() {
    // Minimal valid baseline 8-bit 3-component 320x240 JPEG:
    // SOI (2) + SOF0 segment (19) + SOS marker (2) + payload (4) + EOI (2)
    const unsigned char raw[] = {
        0xFF, 0xD8,
        0xFF, 0xC0, 0x00, 0x11, 0x08, 0x00, 0xF0, 0x01, 0x40, 0x03,
        0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
        0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00,
        0x12, 0x34, 0x56, 0x78,
        0xFF, 0xD9
    };
    std::string valid(reinterpret_cast<const char *>(raw), sizeof(raw));
    if (!Check(valid, None, true, 1)) return 1;
    for (Fault failure : { Missing, FirstRead, Persist, SecondRead, ReadbackMismatch }) {
        if (!Check(valid, failure, false, failure == Missing || failure == FirstRead ? 0 : 1)) return 2;
    }
    for (size_t length : { size_t(0), size_t(17), valid.size() - 1 }) {
        std::string resized = valid;
        resized.resize(length);
        if (!Check(resized, None, false, 0)) return 3;
    }
    // Reject oversized payloads above the checkpoint thumbnail cap.
    {
        std::string oversized(256 * 1024 + 1, '\0');
        oversized[0] = static_cast<char>(0xFF); oversized[1] = static_cast<char>(0xD8);
        oversized[oversized.size() - 2] = static_cast<char>(0xFF);
        oversized[oversized.size() - 1] = static_cast<char>(0xD9);
        if (!Check(oversized, None, false, 0)) return 4;
    }
    // Reject malformed SOI, SOF0 marker (e.g. progressive SOF2), precision,
    // dimensions, component count, missing SOS, and missing EOI.
    for (int offset : { 0, 1, 3, 6, 7, 8, 9, 10, 11, 22, int(valid.size() - 2), int(valid.size() - 1) }) {
        std::string malformed = valid;
        malformed[offset] ^= (offset == 3 ? 2 : 1);
        if (!Check(malformed, None, false, 0)) return 5;
    }
    std::puts("Checkpoint preview: exact JPEG persistence, failed sync/readback and malformed image controls passed");
}
