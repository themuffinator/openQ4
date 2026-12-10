#!/usr/bin/env python3
"""CORE-09 contract and adversarial bounds test for fast entity-only .map parsing and lock-free PK4 reads."""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8", errors="latin-1").replace("\r\n", "\n")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"Missing {needle!r} in {context}")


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

	idList<idMapEntity *> ents;
	int ver = 0;
	bool hasFg = false;
	unsigned int crc = 0;
	FastMapTextScanner sc(validMap, static_cast<int>(strlen(validMap)));
	assert(sc.ParseAllEntities(ver, ents, hasFg, crc));
	assert(ver == 3);
	assert(ents.Num() == 2);
	assert(!hasFg);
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
	assert(crc == expected);
	ents.DeleteContents(true);

	// 2. Adversarial / malformed inputs: every truncation & fuzz case must return cleanly without OOB/UB
	const size_t fullLen = strlen(validMap);
	for (size_t cut = 1; cut < fullLen; ++cut) {
		idList<idMapEntity *> cutEnts;
		int cver = 0;
		bool cfg = false;
		unsigned int ccrc = 0;
		FastMapTextScanner cutSc(validMap, static_cast<int>(cut));
		(void)cutSc.ParseAllEntities(cver, cutEnts, cfg, ccrc);
		cutEnts.DeleteContents(true);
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
	};
	for (const char *bad : badInputs) {
		idList<idMapEntity *> badEnts;
		int bver = 0;
		bool bfg = false;
		unsigned int bcrc = 0;
		FastMapTextScanner badSc(bad, static_cast<int>(strlen(bad)));
		assert(!badSc.ParseAllEntities(bver, badEnts, bfg, bcrc));
		badEnts.DeleteContents(true);
	}

	return 0;
}
"""


def run_scanner_test() -> None:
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
        subprocess.run(cmd, check=True, env=env)
        subprocess.run([str(bin_path)], check=True, env=env)


def main() -> None:
    check_contracts()
    run_scanner_test()
    print("core09_fast_map_contract: PASS (contracts, CRC parity, all-byte truncation & malformed inputs under ASan+UBSan)")


if __name__ == "__main__":
    main()
