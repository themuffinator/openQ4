#!/usr/bin/env python3
"""Run production idStr::GetLastColorCode on wrapped-chat cases, with mutants.

The chat window carries each wrapped line's last color code onto the next
line. An icon or command escape sets no color and must not be carried, and a
^0 reset leaves the default color in effect. ^a-^z and ^A-^Z, ^r included,
are two-byte rainbow colors unless ^c opens an RGB color, ^i an icon or ^n
or ^N a repeat command. Both single reversals (the old `|| S_ESCAPE_COLOR`
test that accepted every escape, and no reset rule) must fail.

The production idStr::IsEscape, with no icon registered at run time, also
reads "^i" and every three printable bytes after it as the same escape as the
name policy's mirror (MPModEscapeLength) and the color editor
(ParseColorEscape) do, and the sweep must notice one engine icon code changed.
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from filesystem_case_segments import function_body

ROOT = Path(__file__).resolve().parents[2]
FIXED_TYPE = "escapeType == S_ESCAPE_COLORINDEX || escapeType == S_ESCAPE_COLOR"
RESET = re.compile(r"\n\t\t// \^0 resets.*?\n\t\t\}\n", re.S)

HARNESS = r'''
#include <cstdio>
#include <cstdlib>
#include <string>
@CONSTANTS@
class idStr {
public:
	idStr() = default;
	idStr( const char *text ) : text( text ) {}
	int Length( void ) const { return static_cast<int>( text.size() ); }
	void Append( const char *s, int count ) { text.append( s, static_cast<size_t>( count ) ); }
	const char *c_str( void ) const { return text.c_str(); }
	static int IsEscape( const char *s, int *type );
	idStr GetLastColorCode( void ) const;
private:
	std::string text;
};
// The production code indexes idStr's buffer as `data`.
#define data text
@PRODUCTION@
#undef data
static int failures = 0;
static void Expect( const char *line, const char *expected ) {
	const std::string actual = idStr( line ).GetLastColorCode().c_str();
	if ( actual != expected ) {
		std::fprintf( stderr, "\"%s\": got \"%s\", expected \"%s\"\n", line, actual.c_str(), expected );
		++failures;
	}
}
int main() {
	Expect( "^1red ^iw01 tail", "^1" );     // an icon after a color sets no color
	Expect( "^1red ^n2^iw01 tail", "^1" ); // nor does a repeat command
	Expect( "^1red^0 plain", "" );         // a ^0 reset leaves the default color
	Expect( "^1red^0 ^2green", "^2" );
	Expect( "^c487orange", "^c487" );
	Expect( "^aRed^rIndigo", "^r" );       // 26-color rainbow ^a..^z
	Expect( "^C123orange", "^C" );         // uppercase ^C stays 2-byte rainbow even before 3 digits
	Expect( "^Iqadgreen", "^I" );          // uppercase ^I stays 2-byte rainbow even before an icon code
	Expect( "^2a^3b", "^3" );
	Expect( "^iw01 only an icon", "" );
	Expect( "plain text", "" );
	Expect( "", "" );
	if ( failures ) return 1;
	std::puts( "idstr_last_color_code: color codes, resets, icons and commands passed" );
	return 0;
}
'''

# The control changes this code in a copy of the engine's icon table.
CONTROL_ICON = '"arr"'
PARITY = r'''
#include <cstdio>
#include "src/game/mp/Moderation.h"
#include "src/ui/retained/ColorText.h"
@CONSTANTS@
class idStr {
public:
	static int IsEscape( const char *s, int *type );
};
class idStrControl {
public:
	static int IsEscape( const char *s, int *type );
};
@PRODUCTION@
// "^i" and every three printable ASCII bytes after it: how many the three readers take differently
static int Sweep( int ( *isEscape )( const char *, int * ), bool report, int &icons ) {
	char text[] = "^i...";
	int mismatches = 0;
	icons = 0;
	for ( int a = ' '; a <= '~'; ++a ) {
		for ( int b = ' '; b <= '~'; ++b ) {
			for ( int c = ' '; c <= '~'; ++c ) {
				text[2] = static_cast<char>( a );
				text[3] = static_cast<char>( b );
				text[4] = static_cast<char>( c );
				int type = 0;
				const int engine = isEscape( text, &type );
				const int mirror = MPModEscapeLength( text );
				const openq4::ui::ParsedEscape editor = openq4::ui::ParseColorEscape( text, 0 );
				const bool icon = type == S_ESCAPE_ICON;
				if ( engine != mirror || engine != static_cast<int>( editor.length ) ||
					icon != ( editor.kind == openq4::ui::ParsedEscapeKind::Icon ) ) {
					if ( ++mismatches <= 8 && report ) {
						std::fprintf( stderr, "\"%s\": IsEscape %d, MPModEscapeLength %d, ParseColorEscape %d\n",
							text, engine, mirror, static_cast<int>( editor.length ) );
					}
				}
				icons += icon ? 1 : 0;
			}
		}
	}
	return mismatches;
}
int main() {
	int icons = 0;
	const int mismatches = Sweep( idStr::IsEscape, true, icons );
	if ( mismatches != 0 || icons == 0 ) {
		std::fprintf( stderr, "%d escapes read differently, %d icons\n", mismatches, icons );
		return 1;
	}
	int controlIcons = 0;
	if ( Sweep( idStrControl::IsEscape, false, controlIcons ) == 0 ) {
		std::fputs( "the sweep did not notice a changed engine icon code\n", stderr );
		return 1;
	}
	std::printf( "idstr_last_color_code: IsEscape, MPModEscapeLength and ParseColorEscape agree on \"^i\" and every "
		"three printable bytes (%d icons); a changed engine icon code fails\n", icons );
	return 0;
}
'''


def constants(header: str) -> str:
    lines = [f"constexpr int {name} = 1 << {bit};"
             for name, bit in re.findall(r"#define\s+(S_ESCAPE_\w+)\s+BIT\((\d+)\)", header)]
    escape = re.search(r"const int C_COLOR_ESCAPE\s*=\s*('.');", header).group(1)
    return "\n".join(lines + [f"constexpr int C_COLOR_ESCAPE = {escape};"])


def run(compiler: str, work: Path, name: str, production: str, header: str, harness: str = HARNESS,
        options: tuple[str, ...] = ("-std=c++17",)) -> subprocess.CompletedProcess:
    source = work / f"{name}.cpp"
    source.write_text(harness.replace("@CONSTANTS@", constants(header)).replace("@PRODUCTION@", production),
                      encoding="latin-1")
    executable = work / (f"{name}.exe" if os.name == "nt" else name)
    subprocess.run([compiler, *options, str(source), "-o", str(executable)], cwd=work, check=True,
                   env=dict(os.environ, TEMP=str(work), TMP=str(work)), timeout=120)
    return subprocess.run([str(executable)], cwd=work, capture_output=True, text=True, timeout=60)


def main() -> None:
    compiler = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if not compiler:
        raise SystemExit("A C++ compiler is required")
    source = (ROOT / "src/idlib/Str.cpp").read_text(encoding="latin-1")
    header = (ROOT / "src/idlib/Str.h").read_text(encoding="latin-1")
    is_escape = function_body(source, "int idStr::IsEscape( const char *s, int* type )")
    production = is_escape + "\n" + function_body(source, "idStr idStr::GetLastColorCode( void ) const")
    if FIXED_TYPE not in production or not RESET.search(production):
        raise SystemExit("GetLastColorCode no longer has the color-type test and the reset rule this test reverses")
    if is_escape.count(CONTROL_ICON) != 1:
        raise SystemExit(f"IsEscape no longer lists the icon code {CONTROL_ICON} the parity control changes")
    mutants = {
        "any-escape": production.replace(FIXED_TYPE, "escapeType == S_ESCAPE_COLORINDEX || S_ESCAPE_COLOR"),
        "no-reset": RESET.sub("\n", production, count=1),
    }
    control = is_escape.replace(CONTROL_ICON, '"zzz"').replace("idStr::", "idStrControl::")
    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="idstr-color-", dir=ROOT / ".tmp") as directory:
        work = Path(directory)
        result = run(compiler, work, "production", production, header)
        if result.returncode:
            raise SystemExit("production failed:\n" + result.stderr)
        print(result.stdout.strip())
        for name, mutant in mutants.items():
            if run(compiler, work, name, mutant, header).returncode == 0:
                raise SystemExit(f"mutant {name} was not rejected")
        print(f"idstr_last_color_code: {len(mutants)} single-reversal controls fail")
        # ColorText needs C++20
        result = run(compiler, work, "parity", is_escape + "\n" + control, header, PARITY,
                     ("-std=c++20", "-I", str(ROOT), str(ROOT / "src/ui/retained/ColorText.cpp")))
        if result.returncode:
            raise SystemExit("parity failed:\n" + result.stderr)
        print(result.stdout.strip())


if __name__ == "__main__":
    main()
