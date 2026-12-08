#!/usr/bin/env python3
"""Round-trip the production save header through a build without a build number.

A source tree without git history (GitHub's "Download ZIP", an exported tree)
builds as build 0. The engine preflight read such a build's own payload as the
current layout and admitted it, while the game module still decoded it as build
0: it skipped every field added within the format version (the player's swim
speed first), and the restore failed at the next sync marker, "marker mismatch
while reading ReadTrace". Every save of such a build failed that way, on any
platform.

The fixture executes the production idSaveGame::WriteBuildNumber,
idRestoreGame::ReadBuildNumber and the layout predicates against
src/framework/SaveGameReleases.h, for numbered and unnumbered builds, and checks
that the engine preflight and the game module read the layout build through the
same function.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from filesystem_case_segments import function_body, reject, require

ROOT = Path(__file__).resolve().parents[2]

SUPPORT = r'''
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

struct idStr {
    std::string text;
    idStr() {}
    idStr(const char* value) : text(value ? value : "") {}
    idStr& operator=(const char* value) { text = value ? value : ""; return *this; }
    static int Icmp(const char* a, const char* b) {
        for(;; ++a, ++b) {
            int ca = *a, cb = *b;
            if(ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
            if(cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
            if(ca != cb) return ca < cb ? -1 : 1;
            if(!ca) return 0;
        }
    }
    int Icmp(const char* other) const { return Icmp(text.c_str(), other); }
    const char* c_str() const { return text.c_str(); }
    bool IsEmpty() const { return text.empty(); }
    void Clear() { text.clear(); }
};
enum extrapolation_t { EXTRAPOLATION_NONE };
template<class type> struct idInterpolateAccelDecelLinear {
    void Init(float, float, float, float, const type&, const type&) {}
};
#define GAME_DLL
@RELEASES_HEADER@

@SAVEGAME_CONSTANTS@

// The building executable's identity, switched between the write and the read.
static int BUILD_NUMBER = 0;
static const char* currentSourceHash = "";
static int currentSourceFileCount = 0;
#define OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH currentSourceHash
#define OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT currentSourceFileCount

const char* OpenQ4SaveGameWireABI() { return "linux-gnuabi-x64-le-raw1"; }
const char* va(const char* format, ...) {
    static char buffer[1024];
    va_list args; va_start(args, format); vsnprintf(buffer, sizeof(buffer), format, args); va_end(args);
    return buffer;
}
struct Common { void DPrintf(const char*, ...) {} } fixtureCommon;
Common* common = &fixtureCommon;

struct Token { bool isString; int value; std::string text; };
static std::vector<Token> stream;

class idSaveGame {
public:
    void WriteInt(const int value) { stream.push_back({false, value, ""}); }
    void WriteString(const char* value) { stream.push_back({true, 0, value}); }
    void WriteBuildNumber(const int value);
    bool openQ4SaveGameSyncMarkersEnabled = false;
    int openQ4SaveGameNextSyncId = 0;
};

class idRestoreGame {
public:
    void ReadInt(int& value) {
        if(next >= stream.size() || stream[next].isString) throw std::runtime_error("header read an int out of step");
        value = stream[next++].value;
    }
    void ReadString(idStr& value) {
        if(next >= stream.size() || !stream[next].isString) throw std::runtime_error("header read a string out of step");
        value = stream[next++].text.c_str();
    }
    void ReadBuildNumber(void);
    bool HasOpenQ4PlayerSwimSpeedSaveField(void) const;
    bool HasOpenQ4PlayerLiquidSoundSaveField(void) const;
    bool HasOpenQ4InterpolatorCacheSaveLayout(void) const;
    bool UsesOpenQ4LegacyScriptReturnOps(void) const;
    bool HasOpenQ4PlayerLiquidSaveFieldForBuild(int firstBuildWithField) const;

    size_t next = 0;
    int buildNumber = 0;
    int openQ4SaveGameLayoutBuild = 0;
    int openQ4SaveGameCompatibilityVersion = 0;
    int openQ4SaveGameCompatibilitySourceFileCount = 0;
    int openQ4SaveGameNextSyncId = 0;
    bool openQ4SaveGameHasCompatibilityStamp = false;
    bool openQ4SaveGameCompatible = false;
    bool openQ4SaveGameSyncMarkersEnabled = false;
    idStr openQ4SaveGameCompatibilityStamp;
    idStr openQ4SaveGameCompatibilityError;
};
'''

MAIN = r'''
static void check(bool condition, const char* what) {
    if(!condition) throw std::runtime_error(what);
}

struct Identity { int build; const char* hash; int files; };

// The header one build writes, read by another (or the same) build.
static idRestoreGame roundTrip(const Identity& writer, const Identity& reader) {
    stream.clear();
    BUILD_NUMBER = writer.build; currentSourceHash = writer.hash; currentSourceFileCount = writer.files;
    idSaveGame out;
    out.WriteBuildNumber(BUILD_NUMBER);
    BUILD_NUMBER = reader.build; currentSourceHash = reader.hash; currentSourceFileCount = reader.files;
    idRestoreGame in;
    in.ReadBuildNumber();
    check(in.next == stream.size(), "the reader left part of the header unread");
    return in;
}

static bool carriesEveryCurrentField(const idRestoreGame& in) {
    if(!in.HasOpenQ4PlayerSwimSpeedSaveField() || !in.HasOpenQ4PlayerLiquidSoundSaveField() ||
       !in.HasOpenQ4InterpolatorCacheSaveLayout() || in.UsesOpenQ4LegacyScriptReturnOps()) {
        return false;
    }
    // every GUI is read with its current definition
    for(const openQ4SaveGameGuiRevision_t& revision : OPENQ4_SAVEGAME_GUI_REVISIONS) {
        if(OpenQ4_FindSaveGameGuiRevision(revision.name, in.openQ4SaveGameLayoutBuild) != NULL) {
            return false;
        }
    }
    return true;
}

int main() {
    try {
        const char* hashA = "8095614689acf3abf6d76e14d13cd9e73268d09c6de975f83340cbb700c014ae";
        const char* hashB = "19351be39d2d4077a74294c0442707ef9565fc7a2fa9af9b81e05fc9aca8b221";
        const Identity unnumbered{0, hashA, 251};
        const Identity otherUnnumbered{0, hashB, 251};
        const Identity numbered{3400, hashA, 251};

        // A build without a build number reads what it wrote with every field it wrote.
        idRestoreGame own = roundTrip(unnumbered, unnumbered);
        check(own.openQ4SaveGameCompatible, "an unnumbered build refused its own payload");
        check(own.buildNumber == 0, "the payload's build number was rewritten");
        check(own.openQ4SaveGameLayoutBuild == OPENQ4_SAVEGAME_CURRENT_LAYOUT,
              "an unnumbered build's own payload is not read as the current layout");
        check(carriesEveryCurrentField(own),
              "an unnumbered build skips fields its own payload carries (the restore desyncs at the next sync marker)");

        // The current layout is at or after every build that changed the layout.
        check(OPENQ4_SAVEGAME_CURRENT_LAYOUT >= OPENQ4_SAVEGAME_BUILD_WITH_PLAYER_SWIM_SPEED &&
              OPENQ4_SAVEGAME_CURRENT_LAYOUT >= OPENQ4_SAVEGAME_BUILD_WITH_PLAYER_LIQUID_SOUND &&
              OPENQ4_SAVEGAME_CURRENT_LAYOUT >= OPENQ4_SAVEGAME_BUILD_WITH_INTERPOLATOR_CACHE_FLAG &&
              OPENQ4_SAVEGAME_CURRENT_LAYOUT >= OPENQ4_SAVEGAME_BUILD_WITH_FIXED_SCRIPT_RETURN_OPS,
              "the current layout predates a field");

        // Another source's unnumbered payload has an unknown layout: it is not
        // read as current (the engine preflight refuses it below its floor).
        idRestoreGame foreign = roundTrip(otherUnnumbered, unnumbered);
        check(foreign.openQ4SaveGameLayoutBuild == 0 && !foreign.HasOpenQ4PlayerSwimSpeedSaveField(),
              "another unnumbered build's payload was read as the current layout");
        idRestoreGame fewerFiles = roundTrip(Identity{0, hashA, 250}, unnumbered);
        check(fewerFiles.openQ4SaveGameLayoutBuild == 0, "a different source file count was read as the current layout");
        idRestoreGame intoNumbered = roundTrip(unnumbered, numbered);
        check(intoNumbered.openQ4SaveGameLayoutBuild == 0, "a numbered build read an unnumbered payload as current");
        check(!OpenQ4_SaveGameIsOwnUnnumberedPayload(0, hashA, -1, 0, hashA, -1),
              "an unknown source file count identified a payload");
        check(!OpenQ4_SaveGameIsOwnUnnumberedPayload(0, NULL, 251, 0, hashA, 251),
              "a missing source stamp identified a payload");

        // Numbered builds are read by the build they carry, as before.
        idRestoreGame same = roundTrip(numbered, numbered);
        check(same.openQ4SaveGameCompatible && same.openQ4SaveGameLayoutBuild == 3400 && carriesEveryCurrentField(same),
              "a numbered build no longer reads its own payload by its build");
        idRestoreGame otherSource = roundTrip(Identity{3400, hashB, 240}, numbered);
        check(otherSource.openQ4SaveGameLayoutBuild == 3400, "a numbered payload's layout depends on its source stamp");
        idRestoreGame older = roundTrip(Identity{700, hashB, 404}, numbered);
        check(older.openQ4SaveGameLayoutBuild == 700 && older.HasOpenQ4PlayerSwimSpeedSaveField() &&
              !older.HasOpenQ4PlayerLiquidSoundSaveField() && !older.HasOpenQ4InterpolatorCacheSaveLayout() &&
              OpenQ4_FindSaveGameGuiRevision("guis/hud.gui", older.openQ4SaveGameLayoutBuild) != NULL,
              "a build-700 payload is not read as the build-700 layout");
        idRestoreGame beforeSwim = roundTrip(Identity{650, hashB, 404}, numbered);
        check(!beforeSwim.HasOpenQ4PlayerSwimSpeedSaveField(), "a payload older than the swim speed reads one");
        idRestoreGame release015 = roundTrip(Identity{2636, hashB, 439}, numbered);
        check(release015.UsesOpenQ4LegacyScriptReturnOps(), "a 0.15.0 payload did not enable legacy script return-op checksum");
        idRestoreGame beforeReturnFix = roundTrip(Identity{3057, hashB, 251}, numbered);
        check(beforeReturnFix.UsesOpenQ4LegacyScriptReturnOps(), "a build-3057 payload did not enable legacy script return-op checksum");
        idRestoreGame atReturnFix = roundTrip(Identity{3058, hashB, 251}, numbered);
        check(!atReturnFix.UsesOpenQ4LegacyScriptReturnOps(), "a build-3058 payload enabled legacy script return-op checksum");

        // A shallow release checkout stamped build 1; its snapshot selects its release's build.
        const openQ4SaveGameRelease_t& release = OPENQ4_SAVEGAME_RELEASES[1];
        idRestoreGame released = roundTrip(Identity{OPENQ4_SAVEGAME_SHALLOW_RELEASE_BUILD, release.sourceHash, release.sourceFileCount}, numbered);
        check(released.openQ4SaveGameLayoutBuild == release.build, "a build-1 release payload lost its release's build");
        idRestoreGame unlisted = roundTrip(Identity{OPENQ4_SAVEGAME_SHALLOW_RELEASE_BUILD, hashA, 404}, numbered);
        check(unlisted.openQ4SaveGameLayoutBuild == OPENQ4_SAVEGAME_SHALLOW_RELEASE_BUILD,
              "an unlisted build-1 payload was given a release's build");

        std::puts("save header: an unnumbered build reads its own payload as the current layout; "
                  "foreign, numbered and release payloads keep their builds");
        return 0;
    } catch(const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
'''


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def constants(source: str, names: tuple[str, ...], context: str) -> str:
    lines = []
    for name in names:
        match = re.search(rf"^(?:static )?const int {name} = [^;\n]+;", source, re.M)
        if not match:
            raise AssertionError(f"Missing constant {name} in {context}")
        lines.append(match.group(0))
    return "\n".join(lines)


def validate_readers(session: str, savegame: str) -> None:
    """Both readers of a payload take its layout build from the one shared function."""
    identity = "BUILD_NUMBER, OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH, OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT );"
    preflight = function_body(session, "static bool Session_ValidateSaveGamePayload(")
    reader = function_body(savegame, "void idRestoreGame::ReadBuildNumber(")
    for body, context, call in (
        (preflight, "engine save preflight", "const int layoutBuild = OpenQ4_SaveGameReadLayoutBuild( payloadVersion, payloadBuild,"),
        (reader, "game module save reader",
         "openQ4SaveGameLayoutBuild = OpenQ4_SaveGameReadLayoutBuild( openQ4SaveGameCompatibilityVersion, buildNumber,"),
    ):
        require(body, call, context)
        tail = body[body.index(call):]
        require(tail[:tail.index(";") + 1], identity, f"{context}: this build's own identity")
    for source, context in ((session, "engine session"), (savegame, "game module save code")):
        # the release-table lookup alone knows nothing of a build without a number
        reject(source, "OpenQ4_SaveGameLayoutBuild(", context)
    require(preflight, "payloadOut->layoutBuild = layoutBuild;", "engine restore scope layout")


def native_source(mode: str) -> str:
    session = read("src/framework/Session.cpp")
    savegame = read(f"src/{mode}/gamesys/SaveGame.cpp")
    header = read(f"src/{mode}/gamesys/SaveGame.h")
    validate_readers(session, savegame)
    code = SUPPORT.replace("@RELEASES_HEADER@", read("src/framework/SaveGameReleases.h"))
    code = code.replace("@SAVEGAME_CONSTANTS@", "\n".join((
        constants(header, ("OPENQ4_SAVEGAME_COMPATIBILITY_MAGIC", "OPENQ4_SAVEGAME_COMPATIBILITY_VERSION",
                           "OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION",
                           "OPENQ4_SAVEGAME_PORTABLE_COMPATIBILITY_VERSION"), "SaveGame.h"),
        constants(savegame, ("OPENQ4_SAVEGAME_BUILD_WITH_PLAYER_SWIM_SPEED",
                             "OPENQ4_SAVEGAME_BUILD_WITH_PLAYER_LIQUID_SOUND"), "SaveGame.cpp"),
    )))
    for signature in (
        "void idSaveGame::WriteBuildNumber(",
        "void idRestoreGame::ReadBuildNumber(",
        "bool idRestoreGame::HasOpenQ4PlayerSwimSpeedSaveField(",
        "bool idRestoreGame::HasOpenQ4PlayerLiquidSoundSaveField(",
        "bool idRestoreGame::HasOpenQ4InterpolatorCacheSaveLayout(",
        "bool idRestoreGame::UsesOpenQ4LegacyScriptReturnOps(",
        "bool idRestoreGame::HasOpenQ4PlayerLiquidSaveFieldForBuild(",
    ):
        code += function_body(savegame, signature) + "\n"
    return code + MAIN


def main() -> None:
    if len(sys.argv) == 4 and sys.argv[1] == "--generate-native":
        Path(sys.argv[3]).write_text(native_source(sys.argv[2]), encoding="utf-8")
        return
    compiler = next((path for name in ("clang++", "g++", "c++") if (path := shutil.which(name))), None)
    if not compiler:
        raise RuntimeError("C++17 compiler required")
    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="save-unnumbered-build-", dir=ROOT / ".tmp") as directory:
        scratch = Path(directory)
        for mode in sys.argv[1:] or ("game",):
            cpp, executable = scratch / (mode + ".cpp"), scratch / (mode + ".exe")
            cpp.write_text(native_source(mode), encoding="utf-8")
            subprocess.run([compiler, "-std=c++17", str(cpp), "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
