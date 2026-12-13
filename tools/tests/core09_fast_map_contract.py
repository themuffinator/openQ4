#!/usr/bin/env python3
"""CORE-09 contract and adversarial bounds test for fast entity-only .map parsing and lock-free PK4 reads."""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(rel: str) -> str:
    # idlib sources may carry 8-bit cp1252 bytes; latin-1 decodes any byte.
    data = (ROOT / rel).read_bytes()
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        text = data.decode("latin-1")
    return text.replace("\r\n", "\n")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"Missing {needle!r} in {context}")


def between(text: str, start: str, end: str, context: str) -> str:
    start_at = text.find(start)
    if start_at < 0:
        raise AssertionError(f"{context}: missing start marker {start!r}")
    end_at = text.find(end, start_at + len(start))
    if end_at < 0:
        raise AssertionError(f"{context}: missing end marker {end!r}")
    return text[start_at:end_at]


def check_contracts() -> None:
    map_h = read("src/idlib/MapFile.h")
    map_cpp = read("src/idlib/mapfile.cpp")
    cm_cpp = read("src/cm/CollisionModel_load.cpp")
    game_cpp = read("src/game/Game_local.cpp")
    unzip_h = read("src/framework/Unzip.h")
    unzip_cpp = read("src/framework/Unzip.cpp")
    fs_cpp = read("src/framework/FileSystem.cpp")

    require(map_h, "bool entityOnly = false", "MapFile.h entity-only parameter")
    require(map_h, "ParseEntitiesOnly(", "MapFile.h Lexer streaming fallback")
    require(map_h, "HasPrimitiveData() const", "MapFile.h const HasPrimitiveData")

    require(map_cpp, "struct FastMapTextScanner", "mapfile.cpp fast text scanner")
    require(map_cpp, "ParseBrushStreamingCRC(", "mapfile.cpp Lexer brush CRC streaming")
    require(map_cpp, "ParsePatchStreamingCRC(", "mapfile.cpp Lexer patch CRC streaming")
    require(map_cpp, "if ( mHasBeenResolved && !hasPrimitiveData )", "mapfile.cpp Resolve entity-only support")

    # Resolve reads mHasBeenResolved, so a freshly constructed map must start with clear flags.
    ctor = between(map_h, "ID_INLINE idMapFile::idMapFile( void ) {", "\n}", "MapFile.h idMapFile constructor")
    for flag in ("mHasExportEntities = false;", "mHasBeenResolved = false;"):
        require(ctor, flag, "MapFile.h idMapFile constructor")

    # Tier 2 streaming CRC reuses one idPlane. FromPoints leaves d unset for collinear points,
    # while the full parse hashes the zeroed plane of a new idMapBrushSide.
    zeroed_from_points = re.compile(r"plane\.Zero\(\);\s*plane\.FromPoints\(")
    for name, start, end in (
        ("ParseBrushStreamingCRC", "bool ParseBrushStreamingCRC(", "bool ParseBrushQ3StreamingCRC("),
        ("ParseBrushQ3StreamingCRC", "bool ParseBrushQ3StreamingCRC(", "bool ParsePatchStreamingCRC("),
    ):
        body = between(map_cpp, start, end, f"mapfile.cpp {name}")
        calls = body.count("plane.FromPoints(")
        if calls == 0 or len(zeroed_from_points.findall(body)) != calls:
            raise AssertionError(f"{name} must zero the reused plane before every FromPoints")

    scanner = between(map_cpp, "struct FastMapTextScanner {", "} // namespace", "mapfile.cpp fast text scanner")
    require(scanner, "memchr( buf, '\\0'", "scanner end at the first NUL, as idLexer")
    require(scanner, "unsigned int intvalue = 0;", "scanner 32-bit integer tokens, as idToken::intvalue")
    if "unsigned long" in scanner:
        raise AssertionError("FastMapTextScanner must not widen integer tokens past idToken's 32 bits")
    require(scanner, "if ( p == commentStart ) {", "SkipBalancedParens unterminated-comment deferral")
    require(scanner, "|| !kQuoted || IsPunctuationText( kStart, kLen )", "scanner quoted entity keys")
    require(scanner, "|| !vQuoted )", "scanner quoted entity values")
    if scanner.count("|| !matQuoted )") != 2:
        raise AssertionError("FastMapTextScanner must require quoted brush and patch materials")

    require(cm_cpp, "if ( !mapFile->HasPrimitiveData() )", "CollisionModel_load.cpp transparent full-parse fallback")
    require(game_cpp, 'com_fastMapParse', "Game_local.cpp fast map parse gate")

    require(unzip_h, "unzSetMemoryMapping", "Unzip.h mmap control")
    require(unzip_h, "unzIsMemoryMapped", "Unzip.h mmap query")
    require(unzip_cpp, "MapViewOfFile(", "Unzip.cpp Windows memory-mapped PK4")
    require(unzip_cpp, "mmap(", "Unzip.cpp POSIX memory-mapped PK4")
    require(fs_cpp, '"fs_mmapPacks"', "FileSystem.cpp fs_mmapPacks cvar")
    require(fs_cpp, "std::atomic<int64_t>\treadCount;", "FileSystem.cpp lock-free atomic readCount")


HARNESS_CPP = r"""
#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>
#include <string>
#include <vector>

static inline unsigned int FloatCRC(float f) {
	unsigned int bits = 0;
	memcpy(&bits, &f, sizeof(bits));
	return bits;
}

static inline unsigned int StringCRC(const char *str) {
	unsigned int crc = 0;
	for (unsigned int i = 0; str[i]; i++) {
		crc ^= str[i] << (i & 3);
	}
	return crc;
}

static inline unsigned int StringCRCLength(const char *str, int len) {
	unsigned int crc = 0;
	for (int i = 0; i < len; i++) {
		crc ^= str[i] << (i & 3);
	}
	return crc;
}

struct idVec3 {
	float x = 0, y = 0, z = 0;
	void Zero() { x = y = z = 0; }
	float operator[](int i) const { return i == 0 ? x : (i == 1 ? y : z); }
};

struct idStr {
	std::string s;
	idStr() = default;
	idStr(const char *p) : s(p ? p : "") {}
	void Empty() { s.clear(); }
	void Append(const char *p, int len) { s.append(p, static_cast<size_t>(len)); }
	const char *c_str() const { return s.c_str(); }
	void StripTrailingWhitespace() {
		while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') s.pop_back();
	}
	static int Icmp(const idStr &a, const char *b) {
		return Icmp(a.s.c_str(), b);
	}
	static int Icmp(const char *a, const char *b) {
		while (*a && *b) {
			int ca = tolower(static_cast<unsigned char>(*a++));
			int cb = tolower(static_cast<unsigned char>(*b++));
			if (ca != cb) return ca - cb;
		}
		return tolower(static_cast<unsigned char>(*a)) - tolower(static_cast<unsigned char>(*b));
	}
	static int Cmpn(const char *a, const char *b, int n) { return strncmp(a, b, static_cast<size_t>(n)); }
	static int Icmpn(const char *a, const char *b, int n) {
		for (int i = 0; i < n; i++) {
			int ca = tolower(static_cast<unsigned char>(a[i]));
			int cb = tolower(static_cast<unsigned char>(b[i]));
			if (ca != cb) return ca - cb;
		}
		return 0;
	}
};

struct idDict {
	std::vector<std::pair<std::string, std::string>> kvs;
	void Set(const idStr &k, const idStr &v) {
		for (auto &kv : kvs) {
			if (idStr::Icmp(kv.first.c_str(), k.c_str()) == 0) { kv.second = v.c_str(); return; }
		}
		kvs.emplace_back(k.c_str(), v.c_str());
	}
	const char *GetString(const char *k) const {
		for (const auto &kv : kvs) {
			if (idStr::Icmp(kv.first.c_str(), k) == 0) return kv.second.c_str();
		}
		return "";
	}
};

struct idMapEntity {
	idDict epairs;
};

template <typename T>
struct idList {
	std::vector<T> items;
	void Append(T v) { items.push_back(v); }
	int Num() const { return static_cast<int>(items.size()); }
	T operator[](int i) const { return items[static_cast<size_t>(i)]; }
	void DeleteContents(bool) { for (auto *p : items) delete p; items.clear(); }
};

struct FakeCommon { void LoadingCheckpoint() {} };
namespace idLib { static FakeCommon *common = nullptr; }
static const int OLD_MAP_VERSION = 1;

// Extracted verbatim FastMapTextScanner from src/idlib/mapfile.cpp:
FAST_SCANNER_PLACEHOLDER

struct ScanResult {
	bool ok = false;
	int version = 0;
	int entities = 0;
	bool funcGroups = false;
	unsigned int crc = 0;
};

// Each case gets its own exact-size heap buffer with no terminator, so a
// sanitizer reports the first read at or past the scanner's end.
static ScanResult ScanExact(const char *src, size_t n) {
	std::unique_ptr<char[]> copy(new char[n]);
	if (n > 0) {
		memcpy(copy.get(), src, n);
	}
	idList<idMapEntity *> ents;
	ScanResult r;
	FastMapTextScanner sc(copy.get(), static_cast<int>(n));
	r.ok = sc.ParseAllEntities(r.version, ents, r.funcGroups, r.crc);
	r.entities = ents.Num();
	ents.DeleteContents(true);
	return r;
}

static ScanResult ScanText(const char *text) {
	return ScanExact(text, strlen(text));
}

// CRC of one brush side in an entity without a "model" key.
static unsigned int SideCRC(float a, float b, float c, float d, const char *material) {
	return FloatCRC(a) ^ FloatCRC(b) ^ FloatCRC(c) ^ FloatCRC(d) ^ StringCRC(material);
}

int main() {
	// 1. Valid Version 3 map with brushDef3, patchDef3, func_group, odd/even model epairs, -0, scientific notation
	const char *validMap =
		"// comment\n"
		"Version 3\n"
		"/* block comment */\n"
		"{\n"
		"\"classname\" \"worldspawn\"\n"
		"\"origin\" \"10 20 30\"\n"
		"{\n"
		"brushDef3\n"
		"{\n"
		"\"editor_epair\" \"ignored\"\n"
		"( -0 1.5 -2.25e-2 128 ) ( ( 0.03125 0 0 ) ( 0 0.03125 0 ) ) \"textures/common/caulk\"\n"
		"( 0 -1 0 64 ) ( ( 0.03125 0 0 ) ( 0 0.03125 0 ) ) \"textures/base/wall\"\n"
		"}\n"
		"}\n"
		"{\n"
		"patchDef3\n"
		"{\n"
		"\"textures/base/trim\"\n"
		"( 2 2 4 4 0 0 0 )\n"
		"(\n"
		"( ( 0 0 0 0 0 ) ( 16 0 0 1 0 ) )\n"
		"( ( 0 16 0 0 1 ) ( 16 16 0 1 1 ) )\n"
		")\n"
		"}\n"
		"}\n"
		"}\n"
		"{\n"
		"\"classname\" \"func_static\"\n"
		"\"model\" \"func_static_1\"\n"
		"\"origin\" \"100 0 0\"\n"
		"{\n"
		"brushDef3\n"
		"{\n"
		"( 1 0 0 -16 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"textures/base/metal\"\n"
		"}\n"
		"}\n"
		"}\n";

	ScanResult r = ScanText(validMap);
	assert(r.ok);
	assert(r.version == 3);
	assert(r.entities == 2);
	assert(!r.funcGroups);
	// Expected CRC manually computed:
	unsigned int expected = 0;
	// worldspawn brush (2 sides, worldspawn has no model epair)
	expected ^= FloatCRC(-0.0f) ^ FloatCRC(1.5f) ^ FloatCRC(-0.0225f) ^ FloatCRC(128.0f) ^ StringCRC("textures/common/caulk");
	expected ^= FloatCRC(0.0f) ^ FloatCRC(-1.0f) ^ FloatCRC(0.0f) ^ FloatCRC(64.0f) ^ StringCRC("textures/base/wall");
	// worldspawn patch (origin zeroed because worldspawn!)
	expected ^= (4u ^ 4u) ^ FloatCRC(0.0f) ^ FloatCRC(0.0f) ^ FloatCRC(0.0f)
		^ FloatCRC(16.0f) ^ FloatCRC(0.0f) ^ FloatCRC(0.0f)
		^ FloatCRC(0.0f) ^ FloatCRC(16.0f) ^ FloatCRC(0.0f)
		^ FloatCRC(16.0f) ^ FloatCRC(16.0f) ^ FloatCRC(0.0f)
		^ StringCRC("textures/base/trim");
	// func_static (1 brush -> odd count -> XOR model)
	expected ^= FloatCRC(1.0f) ^ FloatCRC(0.0f) ^ FloatCRC(0.0f) ^ FloatCRC(-16.0f)
		^ StringCRC("textures/base/metal") ^ StringCRC("func_static_1");
	assert(r.crc == expected);

	// Version 2 map: plain-integer Q2 flag tokens after a material stay on the fast path.
	const char *validMapV2 =
		"Version 2\n"
		"{\n"
		"\"classname\" \"worldspawn\"\n"
		"{\n"
		"brushDef3\n"
		"{\n"
		"( 1 0 0 -16 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"textures/base/metal\" 0 0 0\n"
		"( 0 1 0 8 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"textures/base/wall\" 12 0\n"
		"}\n"
		"}\n"
		"}\n";
	r = ScanText(validMapV2);
	assert(r.ok && r.version == 2 && r.entities == 1);
	assert(r.crc == (SideCRC(1.0f, 0.0f, 0.0f, -16.0f, "textures/base/metal") ^ SideCRC(0.0f, 1.0f, 0.0f, 8.0f, "textures/base/wall")));

	// Comments inside a texture matrix are skipped like Lexer whitespace.
	r = ScanText("Version 3\n{\n{\nbrushDef3\n{\n( 1 0 0 0 ) ( ( 1 0 0 ) /* c */ ( 0 1 0 ) // d\n) \"m\"\n}\n}\n}\n");
	assert(r.ok && r.entities == 1 && r.crc == SideCRC(1.0f, 0.0f, 0.0f, 0.0f, "m"));

	// Integer tokens wrap modulo 2^32 like the 32-bit idToken::intvalue, on LP64 as well.
	r = ScanText("Version 3\n{\n{\nbrushDef3\n{\n( 4294967296 4294967301 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"m\"\n}\n}\n}\n");
	assert(r.ok && r.crc == SideCRC(0.0f, 5.0f, 0.0f, 0.0f, "m"));

	// idLexer ends the text at the first NUL byte, so entities after it are not part of the map.
	static const char nulBetween[] = "Version 3\n{\n\"classname\" \"worldspawn\"\n}\n\0{\n\"classname\" \"light\"\n}\n";
	r = ScanExact(nulBetween, sizeof(nulBetween) - 1);
	assert(r.ok && r.version == 3 && r.entities == 1);

	// 2. Adversarial / malformed inputs: every truncation & fuzz case must return cleanly without OOB/UB
	const struct {
		const char *text;
		size_t len;
	} sweeps[] = {
		{ validMap, strlen(validMap) },
		{ validMapV2, strlen(validMapV2) },
		{ nulBetween, sizeof(nulBetween) - 1 },
	};
	for (const auto &sweep : sweeps) {
		for (size_t cut = 0; cut < sweep.len; ++cut) {
			(void)ScanExact(sweep.text, cut);
		}
	}

	const char *badInputs[] = {
		"Version 1\n{}",
		"Version 3\n{ \"classname\" \"worldspawn\" { brushDef3 { ( 1 2 3 4 ) ((1 2 3)(4 5 6)) \"unterminated\n } } }",
		"Version 3\n{ { patchDef3 { \"m\" ( 65537 65536 1 1 0 0 0 ) ( ) } } }",
		"Version 3\n{ { patchDef2 { \"m\" ( -5 3 0 0 0 ) ( ) } } }",
		"Version 3\n/* unterminated comment",
		"Version 3\n{ \"k\" \"v\" { brushDef { } } }",
		"Version 3\n{ { brushDef3 { ( 0x10 0 0 0 ) ((1 0 0)(0 1 0)) \"m\" } } }",
		"Version 3\n{ { brushDef3 { ( 1.#INF 0 0 0 ) ((1 0 0)(0 1 0)) \"m\" } } }",
		"Version 3\n{ { brushDef3 { ( 1 0 0 0 ) ( ( ( ( } } }",
		// Unterminated block comment inside a texture matrix: must defer, not spin.
		"Version 3\n{ { brushDef3 { ( 1 0 0 0 ) ( ( 1 0 0 ) /* x",
		// Unquoted keys, values and materials, which the Lexer tokenises differently.
		"Version 3\n{ \"classname\" \"worldspawn\" \"angle\" -90\n}",
		"Version 3\n{ classname \"worldspawn\"\n}",
		"Version 3\n{ { brushDef3 { ( 1 0 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) textures/a-b\n} } }",
		"Version 3\n{ { patchDef3 { textures/a ( 1 1 0 0 0 0 0 ) ( ( ( 0 0 0 0 0 ) ) ) } } }",
		// Quoted keys whose text the Lexer compares as punctuation.
		"Version 3\n{ \"}\" \"x\"\n}",
		"Version 3\n{ { brushDef3 { \"(\" \"x\"\n( 1 0 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"m\"\n} } }",
		// The Lexer reads the version number with ReadTokenOnLine.
		"Version\n3\n{ \"classname\" \"worldspawn\"\n}",
		// Version 2 flag tokens that the Lexer splits or rejects.
		"Version 2\n{ { brushDef3 { ( 1 0 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"m\" -1 0 0\n} } }",
		"Version 2\n{ { brushDef3 { ( 1 0 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"m\" 08 0 0\n} } }",
		"Version 2\n{ { brushDef3 { ( 1 0 0 0 ) ( ( 1 0 0 ) ( 0 1 0 ) ) \"m\" \"flag\n} } }",
		// Comments in patch info or UV values may hide ')': defer to the Lexer.
		"Version 3\n{ { patchDef3 { \"m\" ( 1 1 0 0 0 /* ) */ 0 0 ) ( ( ( 0 0 0 0 0 ) ) ) } } }",
		"Version 3\n{ { patchDef3 { \"m\" ( 1 1 0 0 0 0 0 ) ( ( ( 0 0 0 0 // )\n0 ) ) ) } } }",
		// Without the deferral Tier 1 would accept these, but the Lexer rejects them.
		"Version 3\n{ { patchDef3 { \"m\" ( 1 1 0 0 0 0 // )\n( ( ( 0 0 0 0 0 ) ) ) } } }",
		"Version 3\n{ { patchDef3 { \"m\" ( 1 1 0 0 0 0 0 ) ( ( ( 0 0 0 0 0 // )\n) ) } } }",
	};
	for (const char *bad : badInputs) {
		assert(!ScanText(bad).ok);
	}

	// A NUL inside an entity ends the text there and leaves the entity unclosed.
	static const char nulInValue[] = "Version 3\n{\n\"classname\" \"world\0spawn\"\n}\n";
	static const char nulInEntity[] = "Version 3\n{\n\"classname\" \"worldspawn\"\n\0}\n";
	assert(!ScanExact(nulInValue, sizeof(nulInValue) - 1).ok);
	assert(!ScanExact(nulInEntity, sizeof(nulInEntity) - 1).ok);

	return 0;
}
"""


def run_scanner_test() -> bool:
    """Builds and runs the scanner harness; returns True when it ran under ASan+UBSan."""
    map_cpp = read("src/idlib/mapfile.cpp")
    start = map_cpp.index("struct FastMapTextScanner {")
    end = map_cpp.index("} // namespace", start)
    scanner_src = map_cpp[start:end]

    compiler = shutil.which("clang++") or shutil.which("g++")
    if not compiler:
        raise RuntimeError("No C++ compiler found")

    env = dict(os.environ)
    asan_flags = []
    if os.name == "nt" and "clang++" in compiler.lower():
        llvm_lib = Path(compiler).resolve().parent.parent / "lib" / "clang"
        dlls = list(llvm_lib.rglob("clang_rt.asan_dynamic-x86_64.dll"))
        if dlls:
            env["PATH"] = str(dlls[0].parent) + os.pathsep + env.get("PATH", "")
            asan_flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    elif os.name != "nt":
        asan_flags = ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]

    tmp_root = ROOT / ".tmp"
    tmp_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="core09-map-", dir=tmp_root) as td:
        src_path = Path(td) / "fast_map_test.cpp"
        bin_path = Path(td) / ("fast_map_test.exe" if os.name == "nt" else "fast_map_test")
        src_path.write_text(HARNESS_CPP.replace("FAST_SCANNER_PLACEHOLDER", scanner_src), encoding="utf-8")
        cmd = [
            compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
            "-Wno-unused-parameter", "-Wno-unused-function",
            "-D_CRT_SECURE_NO_WARNINGS", *asan_flags,
            str(src_path), "-o", str(bin_path),
        ]
        subprocess.run(cmd, check=True, env=env, timeout=600)
        # A scanner loop that stops advancing must fail the test rather than stall CI.
        subprocess.run([str(bin_path)], check=True, env=env, timeout=120)
    return bool(asan_flags)


def main() -> None:
    check_contracts()
    sanitized = run_scanner_test()
    mode = "under ASan+UBSan" if sanitized else "without sanitizers (no ASan runtime found)"
    print(f"core09_fast_map_contract: PASS (contracts, CRC parity, all-byte truncation & malformed inputs {mode})")


if __name__ == "__main__":
    main()
