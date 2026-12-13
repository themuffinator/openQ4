// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#include "ColorText.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace openq4::ui {
namespace {

// Matches g_color_table[COLOR_INDEX_RAINBOW_A..Z] in src/idlib/Str.cpp.
constexpr std::array<ColorRgb, kRainbowColorCount> kRainbow = {{
	{255,   0,   0}, // a: 0 deg Red
	{255,  68,   0}, // b: 15 deg
	{255, 128,   0}, // c: 30 deg Orange
	{255, 187,   0}, // d: 45 deg
	{255, 255,   0}, // e: 60 deg Yellow
	{187, 255,   0}, // f: 75 deg
	{128, 255,   0}, // g: 90 deg
	{ 68, 255,   0}, // h: 105 deg
	{  0, 255,   0}, // i: 120 deg Green
	{  0, 255,  68}, // j: 135 deg
	{  0, 255, 128}, // k: 150 deg
	{  0, 255, 187}, // l: 165 deg
	{  0, 255, 255}, // m: 180 deg Cyan
	{  0, 187, 255}, // n: 195 deg
	{  0, 128, 255}, // o: 210 deg
	{  0,  68, 255}, // p: 225 deg
	{  0,   0, 255}, // q: 240 deg Blue
	{ 68,   0, 255}, // r: 255 deg Indigo
	{128,   0, 255}, // s: 270 deg Violet
	{187,   0, 255}, // t: 285 deg
	{255,   0, 255}, // u: 300 deg Magenta
	{255,   0, 187}, // v: 315 deg
	{255,   0, 128}, // w: 330 deg
	{255,   0,  68}, // x: 345 deg
	{255, 255, 255}, // y: White
	{128, 128, 128}, // z: Gray
}};

bool IsAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }
bool IsHexDigit(char c) noexcept {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
bool IsAsciiUpper(char c) noexcept { return c >= 'A' && c <= 'Z'; }
bool IsAsciiLower(char c) noexcept { return c >= 'a' && c <= 'z'; }
bool IsAsciiAlpha(char c) noexcept { return IsAsciiLower(c) || IsAsciiUpper(c); }

// idStr::IsEscape's own icon table (src/idlib/Str.cpp): 'w' and two digits, and
// these codes. A code a GUI or a def registers at run time is not known here.
bool IsBuiltinIconCode(std::string_view code) noexcept {
	if (code.size() < 3) return false;
	if (code[0] == 'w' && IsAsciiDigit(code[1]) && IsAsciiDigit(code[2])) return true;
	static constexpr std::string_view kIcons[] = {
		"vce", "vcd", "fde", "fdd", "flm", "fls", "yrd", "nrd",
		"qad", "ds0", "dsp", "sl0", "sf0", "teh", "tea", "sct",
		"grd", "dbl", "rgn", "xxx", "dm0", "wpn",
		"fve", "pse", "dse", "pbe", "rpe", "arr",
	};
	const std::string_view prefix = code.substr(0, 3);
	for (const auto icon : kIcons) {
		if (prefix == icon) return true;
	}
	return false;
}

bool IsKeybindIconCode(std::string_view code) noexcept {
	if (code.size() < 3) return false;
	const char c0 = code[0];
	return (c0 == 'k' || c0 == 'K' || c0 == 'j' || c0 == 'J') && IsHexDigit(code[1]) && IsHexDigit(code[2]);
}

bool WouldCollideWithRgb(std::string_view nextText) noexcept {
	return nextText.size() >= 3 && IsAsciiDigit(nextText[0]) && IsAsciiDigit(nextText[1]) && IsAsciiDigit(nextText[2]);
}

bool IsWhitespaceScalar(std::string_view utf8) noexcept {
	return utf8.size() == 1 && (utf8[0] == ' ' || utf8[0] == '\t');
}

// Decodes one valid UTF-8 scalar starting at `offset`. Returns byte length (1..4), or 0 on invalid.
std::size_t NextUtf8Scalar(std::string_view text, std::size_t offset) noexcept {
	if (offset >= text.size()) return 0;
	const auto c = static_cast<unsigned char>(text[offset]);
	if (c < 0x80) return 1;
	std::size_t len = 0;
	std::uint32_t cp = 0;
	if ((c & 0xe0) == 0xc0) { len = 2; cp = c & 0x1f; }
	else if ((c & 0xf0) == 0xe0) { len = 3; cp = c & 0x0f; }
	else if ((c & 0xf8) == 0xf0) { len = 4; cp = c & 0x07; }
	else return 0;
	if (offset + len > text.size()) return 0;
	for (std::size_t i = 1; i < len; ++i) {
		const auto b = static_cast<unsigned char>(text[offset + i]);
		if ((b & 0xc0) != 0x80) return 0;
		cp = (cp << 6) | (b & 0x3f);
	}
	if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10ffff)) ||
		(cp >= 0xd800 && cp <= 0xdfff)) {
		return 0;
	}
	return len;
}

ColorRgb LegacyColor(char code, ColorRgb defaultColor) noexcept {
	switch (code) {
	case '1': return {255, 0, 0};
	case '2': return {0, 255, 0};
	case '3': return {255, 255, 0};
	case '4': return {51, 153, 255};
	case '5': return {0, 255, 255};
	case '6': return {255, 0, 255};
	case '7': return {255, 255, 255};
	case '8': return {128, 128, 128};
	case '9': return {0, 0, 0};
	case ':': return {240, 158, 13};
	default: return defaultColor;
	}
}

std::string EscapeTokenFor(ColorPaint paint, std::string_view nextVisible) {
	switch (paint.kind) {
	case ColorPaint::Kind::Default:
		return "^0";
	case ColorPaint::Kind::Rainbow: {
		const int idx = std::clamp<int>(paint.a, 0, kRainbowColorCount - 1);
		char letter = static_cast<char>('a' + idx);
		// Use uppercase ^C before 3 ASCII digits so it never parses as ^cDDD RGB,
		// and uppercase ^I before any 3 bytes so it never parses as ^i<icon>: the
		// engine also reads codes registered at run time as icons.
		if (letter == 'c' && WouldCollideWithRgb(nextVisible)) letter = 'C';
		else if (letter == 'i' && nextVisible.size() >= 3) letter = 'I';
		return std::string{'^', letter};
	}
	case ColorPaint::Kind::Legacy:
		return std::string{'^', static_cast<char>(paint.a)};
	case ColorPaint::Kind::Rgb:
		return std::string{'^', 'c',
			static_cast<char>('0' + std::min<int>(paint.a, 9)),
			static_cast<char>('0' + std::min<int>(paint.b, 9)),
			static_cast<char>('0' + std::min<int>(paint.c, 9))};
	}
	return "^0";
}

// Checks whether a visible range contains any non-whitespace character.
std::size_t FindCharIndexAtVisOffset(const ColoredString& parsed, std::size_t visOffset) noexcept {
	for (std::size_t i = 0; i < parsed.chars.size(); ++i) {
		if (visOffset <= parsed.chars[i].visStart) return i;
		if (visOffset < parsed.chars[i].visEnd) return i;
	}
	return parsed.chars.size();
}

// True when `encoded` shows exactly `visible`. An edit that would not is
// refused: a visible caret painted like the letter after it, for one, reads
// back as an escape and swallows that letter.
bool ReadsBackAs(std::string_view encoded, std::string_view visible) {
	return ParseColoredString(encoded).visible == visible;
}

} // namespace

const std::array<ColorRgb, kRainbowColorCount>& RainbowPalette() noexcept {
	return kRainbow;
}

ColorRgb RainbowColor(int index) noexcept {
	if (index < 0 || index >= kRainbowColorCount) return kRainbow[24];
	return kRainbow[static_cast<std::size_t>(index)];
}

ColorRgb ColorPaint::Resolve(ColorRgb defaultColor) const noexcept {
	switch (kind) {
	case Kind::Default: return defaultColor;
	case Kind::Rainbow: return RainbowColor(a);
	case Kind::Legacy: return LegacyColor(static_cast<char>(a), defaultColor);
	case Kind::Rgb: {
		const auto scale = [](std::uint8_t d) -> std::uint8_t {
			return static_cast<std::uint8_t>(std::lround(std::clamp<int>(d, 0, 9) * (255.0 / 9.0)));
		};
		return {scale(a), scale(b), scale(c)};
	}
	}
	return defaultColor;
}

int ColorPaint::NearestRainbowIndex() const noexcept {
	if (kind == Kind::Rainbow) return a < kRainbowColorCount ? static_cast<int>(a) : -1;
	if (kind == Kind::Default) return -1;
	if (kind == Kind::Legacy) {
		switch (static_cast<char>(a)) {
		case '1': return 0;  // Red -> ^a
		case '2': return 8;  // Green -> ^i
		case '3': return 4;  // Yellow -> ^e
		case '4': return 15; // Soft blue -> ^p
		case '5': return 12; // Cyan -> ^m
		case '6': return 20; // Magenta -> ^u
		case '7': return 24; // White -> ^y
		case '8': return 25; // Gray -> ^z
		case ':': return 3;  // Console amber -> ^d
		default: return -1;
		}
	}
	const ColorRgb rgb = Resolve({255, 255, 255});
	int best = -1;
	int bestDist = 3 * 255 * 255 + 1;
	for (int i = 0; i < kRainbowColorCount; ++i) {
		const int dr = int(rgb.r) - int(kRainbow[i].r);
		const int dg = int(rgb.g) - int(kRainbow[i].g);
		const int db = int(rgb.b) - int(kRainbow[i].b);
		const int dist = dr * dr + dg * dg + db * db;
		if (dist < bestDist) {
			bestDist = dist;
			best = i;
		}
	}
	return best;
}

ParsedEscape ParseColorEscape(std::string_view text, std::size_t offset) noexcept {
	ParsedEscape out;
	if (offset + 1 >= text.size() || text[offset] != '^') return out;
	const char next = text[offset + 1];
	const std::size_t rem = text.size() - offset;

	if (next == '0') {
		out.kind = ParsedEscapeKind::Color;
		out.length = 2;
		out.paint = ColorPaint::Default();
		out.setsColor = true;
		return out;
	}
	if ((next >= '1' && next <= '9') || next == ':') {
		out.kind = ParsedEscapeKind::Color;
		out.length = 2;
		out.paint = ColorPaint::Legacy(next);
		out.setsColor = true;
		return out;
	}
	if (next == '+' || next == '-') {
		out.kind = ParsedEscapeKind::Color;
		out.length = 2;
		out.adjustsBrightness = true;
		out.brightnessDelta = (next == '+') ? 1 : -1;
		return out;
	}
	// Lowercase ^cDDD (3 ASCII digits) is Quake 4 5-byte RGB escape.
	if (next == 'c' && rem >= 5 && IsAsciiDigit(text[offset + 2]) && IsAsciiDigit(text[offset + 3]) && IsAsciiDigit(text[offset + 4])) {
		out.kind = ParsedEscapeKind::Color;
		out.length = 5;
		out.paint = ColorPaint::Rgb(text[offset + 2] - '0', text[offset + 3] - '0', text[offset + 4] - '0');
		out.setsColor = true;
		return out;
	}
	// Lowercase ^i<icon> (3 chars for keybind or builtin icon) is Quake 4 5-byte icon escape.
	if (next == 'i' && rem >= 5) {
		const std::string_view iconCode = text.substr(offset + 2, 3);
		if (IsKeybindIconCode(iconCode) || IsBuiltinIconCode(iconCode)) {
			out.kind = ParsedEscapeKind::Icon;
			out.length = 5;
			return out;
		}
	}
	// ^n<digit>^<valid escape> / ^N<digit>^<valid escape> is 3-byte repeat command.
	if ((next == 'n' || next == 'N') && rem >= 5 && IsAsciiDigit(text[offset + 2]) && text[offset + 3] == '^') {
		const ParsedEscape sub = ParseColorEscape(text, offset + 3);
		if (sub.kind != ParsedEscapeKind::None) {
			out.kind = ParsedEscapeKind::Command;
			out.length = 3;
			return out;
		}
	}
	// 2-byte QL rainbow escape ^a..^z / ^A..^Z.
	if (IsAsciiAlpha(next)) {
		const int idx = IsAsciiLower(next) ? (next - 'a') : (next - 'A');
		out.kind = ParsedEscapeKind::Color;
		out.length = 2;
		out.paint = ColorPaint::Rainbow(idx);
		out.setsColor = true;
		return out;
	}
	return out;
}

bool HasColorEscapes(std::string_view text) noexcept {
	for (std::size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '^') {
			const ParsedEscape esc = ParseColorEscape(text, i);
			if (esc.kind == ParsedEscapeKind::Color) return true;
			if (esc.length > 0) i += esc.length - 1;
		}
	}
	return false;
}

ColoredString ParseColoredString(std::string_view encoded) {
	ColoredString result;
	result.visible.reserve(encoded.size());
	result.chars.reserve(encoded.size());
	ColorPaint current = ColorPaint::Default();

	for (std::size_t i = 0; i < encoded.size(); ) {
		if (encoded[i] == '^') {
			const ParsedEscape esc = ParseColorEscape(encoded, i);
			if (esc.kind != ParsedEscapeKind::None && esc.length > 0) {
				if (esc.setsColor) current = esc.paint;
				i += esc.length;
				continue;
			}
		}
		std::size_t len = NextUtf8Scalar(encoded, i);
		if (len == 0) {
			++i;
			continue;
		}
		StyledChar ch;
		ch.utf8.assign(encoded.data() + i, len);
		ch.paint = current;
		ch.rawStart = i;
		ch.rawEnd = i + len;
		ch.visStart = result.visible.size();
		result.visible.append(ch.utf8);
		ch.visEnd = result.visible.size();
		result.chars.push_back(std::move(ch));
		i += len;
	}
	return result;
}

std::string EncodeColoredString(const ColoredString& input) {
	if (input.chars.empty()) return {};

	// Whitespace-aware optimization: spaces have no visible ink, so coalesce them
	// into the preceding active color (or next color if leading) to avoid wasting
	// 2-byte escapes on invisible spaces.
	std::vector<ColorPaint> effective(input.chars.size());
	for (std::size_t i = 0; i < input.chars.size(); ++i) {
		effective[i] = input.chars[i].paint;
	}

	// First pass: find the first non-whitespace character's color.
	// Leading whitespace stays Default (0 bytes needed!).
	std::size_t i = 0;
	while (i < effective.size() && IsWhitespaceScalar(input.chars[i].utf8)) {
		effective[i] = ColorPaint::Default();
		++i;
	}
	ColorPaint carried = ColorPaint::Default();
	for (; i < effective.size(); ++i) {
		if (IsWhitespaceScalar(input.chars[i].utf8)) {
			effective[i] = carried;
		} else {
			carried = effective[i];
		}
	}

	std::string out;
	out.reserve(input.visible.size() + 32);
	ColorPaint emitted = ColorPaint::Default();

	for (std::size_t idx = 0; idx < input.chars.size(); ++idx) {
		const ColorPaint want = effective[idx];
		if (want != emitted) {
			const std::string_view remainingVisible(
				input.visible.data() + input.chars[idx].visStart,
				input.visible.size() - input.chars[idx].visStart);
			std::string token = EscapeTokenFor(want, remainingVisible);
			// ^n (or ^N), one digit and an escape read as the repeat command
			// "^n<digit>^..", which hides the digit. A lone digit before the next
			// run's escape, or ending the text (the game prints an escape after a
			// name: "%s^0: %s"), takes the nearest RGB escape instead: ^c079 is
			// (0,198,255), ^n (0,187,255).
			const std::string& ch = input.chars[idx].utf8;
			if (token == "^n" && ch.size() == 1 && IsAsciiDigit(ch[0])) {
				std::size_t next = idx + 1;
				while (next < input.chars.size() && IsWhitespaceScalar(input.chars[next].utf8)) ++next;
				if (next == input.chars.size() || (next == idx + 1 && effective[next] != want)) token = "^c079";
			}
			out += token;
			emitted = want;
		}
		out += input.chars[idx].utf8;
	}
	return out;
}

std::size_t MapRawToVisibleOffset(const ColoredString& parsed, std::size_t rawOffset) noexcept {
	for (const auto& ch : parsed.chars) {
		if (rawOffset <= ch.rawStart) return ch.visStart;
		if (rawOffset < ch.rawEnd) return ch.visStart;
	}
	return parsed.visible.size();
}

std::size_t MapVisibleToRawOffset(const ColoredString& parsed, std::size_t encodedSize, std::size_t visOffset) noexcept {
	if (visOffset == 0) return 0;
	for (std::size_t i = 0; i < parsed.chars.size(); ++i) {
		const auto& ch = parsed.chars[i];
		if (visOffset <= ch.visStart) return i == 0 ? 0 : ch.rawStart;
		if (visOffset < ch.visEnd) return i == 0 ? 0 : ch.rawStart;
	}
	return encodedSize;
}

std::size_t SnapVisibleBoundary(const ColoredString& parsed, std::size_t visOffset) noexcept {
	for (const auto& ch : parsed.chars) {
		if (visOffset <= ch.visStart) return ch.visStart;
		if (visOffset < ch.visEnd) return ch.visStart;
	}
	return parsed.visible.size();
}

ColorPaint InheritedPaintAt(const ColoredString& parsed, std::size_t visCaret) noexcept {
	if (parsed.chars.empty() || visCaret == 0) return ColorPaint::Default();
	const std::size_t idx = FindCharIndexAtVisOffset(parsed, visCaret);
	if (idx == 0) return ColorPaint::Default();
	// Walk backward past whitespace to find the meaningful ink color before the caret.
	for (std::size_t j = idx; j > 0; --j) {
		if (!IsWhitespaceScalar(parsed.chars[j - 1].utf8)) {
			return parsed.chars[j - 1].paint;
		}
	}
	return parsed.chars[idx - 1].paint;
}

bool PaintVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	ColorPaint paint, std::size_t maxBytes, std::string& outEncoded, std::size_t& outNeededBytes) {
	ColoredString parsed = ParseColoredString(encoded);
	const std::size_t lo = SnapVisibleBoundary(parsed, std::min(visFirst, visLast));
	const std::size_t hi = SnapVisibleBoundary(parsed, std::max(visFirst, visLast));
	const std::size_t startIdx = FindCharIndexAtVisOffset(parsed, lo);
	const std::size_t endIdx = FindCharIndexAtVisOffset(parsed, hi);

	for (std::size_t i = startIdx; i < endIdx; ++i) {
		parsed.chars[i].paint = paint;
	}
	std::string candidate = EncodeColoredString(parsed);
	outNeededBytes = candidate.size();
	if (candidate.size() > maxBytes || !ReadsBackAs(candidate, parsed.visible)) return false;
	outEncoded = std::move(candidate);
	return true;
}

bool ApplyGradientVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	int preset, std::size_t maxBytes, std::string& outEncoded, std::size_t& outNeededBytes) {
	ColoredString parsed = ParseColoredString(encoded);
	std::size_t lo = SnapVisibleBoundary(parsed, std::min(visFirst, visLast));
	std::size_t hi = SnapVisibleBoundary(parsed, std::max(visFirst, visLast));
	if (lo == hi) {
		lo = 0;
		hi = parsed.visible.size();
	}
	const std::size_t startIdx = FindCharIndexAtVisOffset(parsed, lo);
	const std::size_t endIdx = FindCharIndexAtVisOffset(parsed, hi);

	// Collect non-whitespace indices in the target range.
	std::vector<std::size_t> targets;
	for (std::size_t i = startIdx; i < endIdx; ++i) {
		if (!IsWhitespaceScalar(parsed.chars[i].utf8)) targets.push_back(i);
	}
	if (targets.empty()) {
		outNeededBytes = encoded.size();
		return false;
	}

	// Build desired hue stops.
	// If preset < 0 and the first & last target characters have two distinct
	// chromatic rainbow hues (0..23), interpolate the shortest arc between them.
	std::vector<int> stops;
	const int firstHue = parsed.chars[targets.front()].paint.NearestRainbowIndex();
	const int lastHue = parsed.chars[targets.back()].paint.NearestRainbowIndex();
	if (preset < 0 && firstHue >= 0 && firstHue < 24 && lastHue >= 0 && lastHue < 24 && firstHue != lastHue) {
		int diff = lastHue - firstHue;
		if (diff > 12) diff -= 24;
		if (diff < -12) diff += 24;
		const std::size_t n = targets.size();
		stops.reserve(n);
		for (std::size_t k = 0; k < n; ++k) {
			const double t = n > 1 ? static_cast<double>(k) / static_cast<double>(n - 1) : 0.0;
			int hue = static_cast<int>(std::lround(firstHue + diff * t)) % 24;
			if (hue < 0) hue += 24;
			stops.push_back(hue);
		}
	} else {
		// Curated Quake presets cycled by `preset % 4`.
		static constexpr int kPreset0[] = {0, 2, 4, 8, 12, 16, 20};      // Full QL Rainbow
		static constexpr int kPreset1[] = {0, 1, 2, 3, 4, 24};           // Solar Flame (Red->Orange->Yellow->White)
		static constexpr int kPreset2[] = {8, 10, 12, 14, 16, 18, 20};   // Rail Plasma (Green->Cyan->Blue->Magenta)
		static constexpr int kPreset3[] = {4, 3, 2, 1, 0, 23, 22};       // Strogg Heat (Yellow->Amber->Red->Crimson)
		const int* table = kPreset0;
		std::size_t tableLen = std::size(kPreset0);
		switch (preset >= 0 ? (preset % 4) : 0) {
		case 1: table = kPreset1; tableLen = std::size(kPreset1); break;
		case 2: table = kPreset2; tableLen = std::size(kPreset2); break;
		case 3: table = kPreset3; tableLen = std::size(kPreset3); break;
		default: break;
		}
		const std::size_t n = targets.size();
		stops.reserve(n);
		for (std::size_t k = 0; k < n; ++k) {
			const double pos = n > 1 ? (static_cast<double>(k) * static_cast<double>(tableLen - 1)) / static_cast<double>(n - 1) : 0.0;
			const std::size_t idx = std::min<std::size_t>(tableLen - 1, static_cast<std::size_t>(std::lround(pos)));
			stops.push_back(table[idx]);
		}
	}

	// Try the finest band count that fits within maxBytes (binary/descending search from targets.size() down to 1).
	const std::size_t maxBands = std::min<std::size_t>(targets.size(), 26);
	std::string bestCandidate;
	std::size_t smallestSize = std::string::npos;

	// Encodes `bands` bands; false when the result would not read back as the same text.
	auto tryBands = [&](std::size_t bands, std::string& candidateOut) {
		ColoredString trial = parsed;
		for (std::size_t k = 0; k < targets.size(); ++k) {
			const std::size_t band = (k * bands) / targets.size();
			const std::size_t stopIdx = bands > 1
				? (band * (stops.size() - 1)) / (bands - 1)
				: 0;
			trial.chars[targets[k]].paint = ColorPaint::Rainbow(stops[stopIdx]);
		}
		candidateOut = EncodeColoredString(trial);
		return ReadsBackAs(candidateOut, parsed.visible);
	};

	// First check full resolution, then binary search if needed.
	if (tryBands(maxBands, bestCandidate) && bestCandidate.size() <= maxBytes) {
		outNeededBytes = bestCandidate.size();
		outEncoded = std::move(bestCandidate);
		return true;
	}
	smallestSize = bestCandidate.size();

	std::size_t loB = 1, hiB = maxBands > 1 ? maxBands - 1 : 1;
	bool found = false;
	std::string foundEncoded;
	while (loB <= hiB) {
		const std::size_t mid = loB + (hiB - loB) / 2;
		std::string trial;
		const bool readsBack = tryBands(mid, trial);
		smallestSize = std::min(smallestSize, trial.size());
		if (readsBack && trial.size() <= maxBytes) {
			found = true;
			foundEncoded = std::move(trial);
			loB = mid + 1;
		} else {
			if (mid == 0) break;
			hiB = mid - 1;
		}
	}
	if (found) {
		outNeededBytes = foundEncoded.size();
		outEncoded = std::move(foundEncoded);
		return true;
	}
	outNeededBytes = smallestSize;
	return false;
}

bool ReplaceVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast,
	std::string_view inserted, bool parseEscapesInInserted, ColorPaint activeBrush,
	std::size_t maxBytes, std::string& outEncoded, std::size_t& outNewVisCaret) {
	ColoredString base = ParseColoredString(encoded);
	const std::size_t lo = SnapVisibleBoundary(base, std::min(visFirst, visLast));
	const std::size_t hi = SnapVisibleBoundary(base, std::max(visFirst, visLast));
	const std::size_t startIdx = FindCharIndexAtVisOffset(base, lo);
	const std::size_t endIdx = FindCharIndexAtVisOffset(base, hi);

	std::vector<StyledChar> insertedChars;
	if (parseEscapesInInserted) {
		// Seed parsed escapes with activeBrush so leading uncolored pasted text
		// takes the active brush, while explicit escapes in pasted text override it.
		ColorPaint current = activeBrush;
		for (std::size_t i = 0; i < inserted.size(); ) {
			if (inserted[i] == '^') {
				const ParsedEscape esc = ParseColorEscape(inserted, i);
				if (esc.kind != ParsedEscapeKind::None && esc.length > 0) {
					if (esc.setsColor) current = esc.paint;
					i += esc.length;
					continue;
				}
				// Drop stray bare carets so pasted text cannot corrupt subsequent chars.
				++i;
				continue;
			}
			const auto c = static_cast<unsigned char>(inserted[i]);
			if (c < 0x20 || c == 0x7f) {
				++i;
				continue;
			}
			const std::size_t len = NextUtf8Scalar(inserted, i);
			if (len == 0) { ++i; continue; }
			StyledChar ch;
			ch.utf8.assign(inserted.data() + i, len);
			ch.paint = current;
			insertedChars.push_back(std::move(ch));
			i += len;
		}
		// Reject control-only / bare-caret / escape-only pastes that yield zero
		// visible characters so pasting garbage never deletes the user's selection.
		if (!inserted.empty() && insertedChars.empty()) return false;
	} else {
		for (std::size_t i = 0; i < inserted.size(); ) {
			const auto c = static_cast<unsigned char>(inserted[i]);
			// Bare caret is refused in hidden-caret mode so typed text never creates
			// ambiguous escape tokens on the wire.
			if (c == '^') return false;
			if (c < 0x20 || c == 0x7f) return false;
			const std::size_t len = NextUtf8Scalar(inserted, i);
			if (len == 0) return false;
			StyledChar ch;
			ch.utf8.assign(inserted.data() + i, len);
			ch.paint = activeBrush;
			insertedChars.push_back(std::move(ch));
			i += len;
		}
	}

	ColoredString rebuilt;
	rebuilt.chars.reserve(base.chars.size() - (endIdx - startIdx) + insertedChars.size());
	std::size_t visPos = 0;
	auto appendChar = [&](StyledChar ch) {
		ch.visStart = visPos;
		rebuilt.visible.append(ch.utf8);
		visPos = rebuilt.visible.size();
		ch.visEnd = visPos;
		rebuilt.chars.push_back(std::move(ch));
	};
	for (std::size_t i = 0; i < startIdx; ++i) appendChar(std::move(base.chars[i]));
	for (auto& ch : insertedChars) appendChar(std::move(ch));
	const std::size_t newVisCaret = visPos;
	for (std::size_t i = endIdx; i < base.chars.size(); ++i) appendChar(std::move(base.chars[i]));

	std::string candidate = EncodeColoredString(rebuilt);
	if (candidate.size() > maxBytes || !ReadsBackAs(candidate, rebuilt.visible)) return false;
	outEncoded = std::move(candidate);
	outNewVisCaret = newVisCaret;
	return true;
}

std::string CopyVisibleRange(std::string_view encoded, std::size_t visFirst, std::size_t visLast) {
	ColoredString parsed = ParseColoredString(encoded);
	const std::size_t lo = SnapVisibleBoundary(parsed, std::min(visFirst, visLast));
	const std::size_t hi = SnapVisibleBoundary(parsed, std::max(visFirst, visLast));
	const std::size_t startIdx = FindCharIndexAtVisOffset(parsed, lo);
	const std::size_t endIdx = FindCharIndexAtVisOffset(parsed, hi);

	ColoredString slice;
	std::size_t visPos = 0;
	for (std::size_t i = startIdx; i < endIdx; ++i) {
		StyledChar ch = parsed.chars[i];
		ch.visStart = visPos;
		slice.visible.append(ch.utf8);
		visPos = slice.visible.size();
		ch.visEnd = visPos;
		slice.chars.push_back(std::move(ch));
	}
	return EncodeColoredString(slice);
}

std::string StripAllColorEscapes(std::string_view encoded) {
	return ParseColoredString(encoded).visible;
}

namespace {
std::string EncodeRmlText(std::string_view text) {
	std::string out;
	out.reserve(text.size());
	for (const char c : text) {
		switch (c) {
			case '&': out += "&amp;"; break;
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			case '"': out += "&quot;"; break;
			default: out.push_back(c); break;
		}
	}
	return out;
}
} // namespace

std::string BuildColoredRml(std::string_view encoded, std::uint8_t baseAlpha) {
	if (!HasColorEscapes(encoded)) {
		return EncodeRmlText(encoded);
	}
	const ColoredString parsed = ParseColoredString(encoded);
	if (parsed.chars.empty()) return {};

	std::string rml;
	rml.reserve(encoded.size() * 2);

	std::size_t i = 0;
	while (i < parsed.chars.size()) {
		const ColorPaint runPaint = parsed.chars[i].paint;
		std::string runText;
		while (i < parsed.chars.size() && parsed.chars[i].paint == runPaint) {
			runText += parsed.chars[i].utf8;
			++i;
		}
		const std::string escaped = EncodeRmlText(runText);
		if (runPaint.IsDefault()) {
			rml += escaped;
		} else {
			const ColorRgb rgb = runPaint.Resolve({255, 255, 255});
			char styleBuf[64];
			std::snprintf(styleBuf, sizeof(styleBuf), "<span style=\"color:rgba(%u,%u,%u,%u);\">",
				static_cast<unsigned>(rgb.r), static_cast<unsigned>(rgb.g),
				static_cast<unsigned>(rgb.b), static_cast<unsigned>(baseAlpha));
			rml += styleBuf;
			rml += escaped;
			rml += "</span>";
		}
	}
	return rml;
}

namespace {
// One pass of SanitizeRetainedColoredText (below).
std::string SanitizeRetainedColoredTextPass(std::string_view text, std::size_t maxBytes, int maxLines) {
	if (maxBytes == 0) return {};
	std::string out;
	out.reserve(std::min<std::size_t>(text.size(), maxBytes));
	struct Token { std::size_t start; bool colorOnly; };
	std::vector<Token> tokens;
	int lines = 1;
	bool lineStart = true;

	for (std::size_t i = 0; i < text.size(); ) {
		if (text[i] == '^') {
			const ParsedEscape esc = ParseColorEscape(text, i);
			if (esc.kind == ParsedEscapeKind::Color && esc.length > 0) {
				if (out.size() + esc.length > maxBytes) break;
				tokens.push_back({out.size(), true});
				out.append(text.data() + i, esc.length);
				i += esc.length;
				continue;
			}
			if (esc.kind != ParsedEscapeKind::None && esc.length > 0) {
				i += esc.length;
				continue;
			}
		}
		const auto c = static_cast<unsigned char>(text[i]);
		if (c == '\n' || c == '\t') {
			const char last = out.empty() ? '\n' : out.back();
			if (c != '\t' && lines < maxLines && !lineStart) {
				if (out.size() + 1 > maxBytes) break;
				tokens.push_back({out.size(), false});
				out += '\n';
				++lines;
				lineStart = true;
			} else if (!lineStart && last != ' ' && out.size() + 1 <= maxBytes) {
				tokens.push_back({out.size(), false});
				out += ' ';
			}
			++i;
			continue;
		}
		if (c < 0x20 || c == 0x7f || (c == ' ' && lineStart)) {
			++i;
			continue;
		}
		const std::size_t len = NextUtf8Scalar(text, i);
		if (len == 0) {
			++i;
			continue;
		}
		if (out.size() + len > maxBytes) break;
		tokens.push_back({out.size(), false});
		out.append(text.data() + i, len);
		lineStart = false;
		i += len;
	}
	auto trimTail = [&]() {
		while (!tokens.empty()) {
			const auto& back = tokens.back();
			const bool trailingSpace = !back.colorOnly && back.start + 1 == out.size() &&
				(out[back.start] == '\n' || out[back.start] == ' ');
			if (!trailingSpace) break;
			out.resize(back.start);
			tokens.pop_back();
		}
	};
	trimTail();
	// Check `#str_` on the visible text (ignoring any leading color escapes) so
	// `"^a#str_123"` cannot sneak into translation lookup, even at exact maxBytes.
	const std::string visible = StripAllColorEscapes(out);
	bool anyVisible = false;
	for (const char ch : visible) {
		if (ch != ' ' && ch != '\n') { anyVisible = true; break; }
	}
	if (!anyVisible) return {};
	if (visible.size() >= 5 &&
		visible[0] == '#' &&
		(visible[1] == 's' || visible[1] == 'S') &&
		(visible[2] == 't' || visible[2] == 'T') &&
		(visible[3] == 'r' || visible[3] == 'R') &&
		visible[4] == '_') {
		while (out.size() + 1 > maxBytes && !tokens.empty()) {
			out.resize(tokens.back().start);
			tokens.pop_back();
			while (!tokens.empty() && tokens.back().colorOnly) {
				out.resize(tokens.back().start);
				tokens.pop_back();
			}
			trimTail();
		}
		if (out.size() + 1 <= maxBytes) {
			out.insert(out.begin(), ' ');
		} else {
			return {};
		}
	}
	return out;
}
} // namespace

std::string SanitizeRetainedColoredText(std::string_view text, std::size_t maxBytes, int maxLines) {
	// Dropping a control character, a space at a line's start, an icon or a
	// repeat can join a kept escape to what follows it ("^n1\x01^0x" leaves the
	// repeat "^n1^0"), so the result is sanitized again until it stays the
	// same: every escape left then reads as it was kept.
	std::string out = SanitizeRetainedColoredTextPass(text, maxBytes, maxLines);
	for (int pass = 0; pass < 256; ++pass) {
		std::string next = SanitizeRetainedColoredTextPass(out, maxBytes, maxLines);
		if (next == out) break;
		out = std::move(next);
	}
	return out;
}

} // namespace openq4::ui
