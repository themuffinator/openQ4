// Exercise the production worker with storage faults, without a GPU or VFS.
#include <chrono>
#include <cstdio>
#include <initializer_list>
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
static void Append(std::string &out, std::initializer_list<int> bytes) {
    for (int value : bytes) out += static_cast<char>(value);
}
// Appends a marker segment and returns the offset of its 0xFF.
static size_t AppendSegment(std::string &out, int marker, const std::string &payload) {
    const size_t at = out.size();
    const size_t length = payload.size() + 2;
    Append(out, { 0xFF, marker, int(length >> 8), int(length & 0xFF) });
    out += payload;
    return at;
}
int main() {
    // A baseline 8-bit 3-component 320x240 JPEG laid out as jpeg-6 writes the
    // renderer's thumbnail: SOI, JFIF APP0, one DQT per table, SOF0, one DHT
    // per table, SOS, entropy-coded data, EOI.
    std::string valid;
    Append(valid, { 0xFF, 0xD8 });
    std::string jfif;
    Append(jfif, { 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00 });
    const size_t app0 = AppendSegment(valid, 0xE0, jfif);
    for (int table = 0; table < 2; ++table) {
        std::string quant(1, static_cast<char>(table));
        for (int i = 0; i < 64; ++i) quant += static_cast<char>(2 + i + table * 2);
        AppendSegment(valid, 0xDB, quant);
    }
    std::string frame;
    Append(frame, { 0x08, 0x00, 0xF0, 0x01, 0x40, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01 });
    const size_t sof = AppendSegment(valid, 0xC0, frame);
    size_t dht = 0;
    for (int table : { 0x00, 0x10, 0x01, 0x11 }) {
        // twelve codes: one of length 2, five of length 3, one each of lengths 4 to 9
        std::string huffman(1, static_cast<char>(table));
        Append(huffman, { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 });
        for (int symbol = 0; symbol < 12; ++symbol) huffman += static_cast<char>(symbol);
        const size_t at = AppendSegment(valid, 0xC4, huffman);
        if (table == 0x00) dht = at;
    }
    std::string scan;
    Append(scan, { 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3F, 0x00 });
    const size_t sos = AppendSegment(valid, 0xDA, scan);
    Append(valid, { 0x12, 0x34, 0x56, 0x78, 0xFF, 0xD9 });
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
    for (size_t offset : { size_t(0), size_t(1), sof + 1, sof + 4, sof + 5, sof + 6, sof + 7, sof + 8, sof + 9,
            sos + 1, valid.size() - 2, valid.size() - 1 }) {
        std::string malformed = valid;
        malformed[offset] ^= (offset == sof + 1 ? 2 : 1);
        if (!Check(malformed, None, false, 0)) return 5;
    }
    // Reject a non-baseline frame marker (SOF1) where a DHT stood, and an APP0
    // length that runs past its segment.
    {
        std::string malformed = valid;
        malformed[dht + 1] = static_cast<char>(0xC1);
        if (!Check(malformed, None, false, 0)) return 6;
        malformed = valid;
        malformed[app0 + 3] = static_cast<char>(0x11);
        if (!Check(malformed, None, false, 0)) return 6;
    }
    std::puts("Checkpoint preview: exact JPEG persistence, failed sync/readback and malformed image controls passed");
}
